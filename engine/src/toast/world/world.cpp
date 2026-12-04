#include "world.hpp"

#include "camera.hpp"
#include "toast/physics/simulator.hpp"
#include "tree_lock.hpp"
#include "workspace_events.hpp"
#include "world_test_access.hpp"

#include <sstream>
#include <toast/assets/asset_manager.hpp>
#include <toast/assets/types.hpp>
#include <toast/renderer/vulkan_renderer.hpp>
#include <toast/scripting/script_dispatch.hpp>
#include <toast/scripting/script_runtime.hpp>
#include <toast/uri_handler.hpp>
#include <toast/voxel/nodes/voxel_node.hpp>

namespace toast {

using namespace _detail;

World::World() {
	ZoneScoped;
	instance = this;

	m.listener.subscribe<event::LoadNode>("load_node", [](event::LoadNode& e) {
		loadNode(e.uid);
		return false;
	});

	m.listener.subscribe<event::LoadNodeByURI>("load_node_uri", [](event::LoadNodeByURI& e) {
		loadNode(e.uri);
		return false;
	});

	m.listener.subscribe<event::SetWorldRoot>("set_world_root", [](event::SetWorldRoot& e) {
		setRoot(*e.node);
		return false;
	});

	m.listener.subscribe<event::CacheNode>("cache_node", [](event::CacheNode& e) {
		cacheNode(*e.node);
		return false;
	});

	m.listener.subscribe<event::DestroyNode>("destroy_node", [](event::DestroyNode& e) {
		destroyNode(*e.node);
		return false;
	});

	m.listener.subscribe<event::MakeNodeGlobal>("make_node_global", [](event::MakeNodeGlobal& e) {
		instance->moveToGlobal(*e.node);
		return false;
	});

	m.listener.subscribe<event::AttachNode>("attach_node", [](event::AttachNode& e) {
		instance->moveToChild(*e.node, *e.parent);
		return false;
	});

	TOAST_INFO("World", "Created world");
}

World::~World() {
	ZoneScoped;
	for (auto& f : m.load_futures) {
		if (f.valid()) {
			f.wait();
		}
	}

	TOAST_INFO("World", "Destroyed world");
}

void World::tick() {
	ZoneScoped;

	/* The tick is more or less split into 6 stages
	 *   1: queue draining
	 *   2: earlyTick [dispatch]
	 *   3: transform update
	 *   4: tick [dispatch]
	 *   5: accumulation update (physicsTick runs before each fixed step)
	 *   6: lateTick [dispatch]
	 *
	 * The only real discrepancy is that the accumulation update will not be handled
	 * by the world but from the physics::Simulator class
	 */

	drainDestroyQueue();
	drainLoadQueue();
	drainSpawnQueue();

	m_scheduler.runPhase(m_scheduler.schedule.early_tick, TickFunctionList::early_tick, "early_tick");
	VoxelNode::refreshQueuedVolumes();

	if (trees.root.exists()) {
		INodeOwner::updateTransforms(*trees.root);
	}
	for (auto& g : trees.global) {
		INodeOwner::updateTransforms(*g);
	}

	m_scheduler.runPhase(m_scheduler.schedule.tick, TickFunctionList::tick, "tick");

	const auto step_result = m_accumulator.tick(Time::delta(), [&]() {
		m_scheduler.runPhaseSerial(m_scheduler.schedule.physics_tick, TickFunctionList::physics_tick, "physics_tick");
		physics::Simulator::callTick();
	});
	physics::Simulator::recordTickBurst(step_result.steps, step_result.time_budget_reached);
	physics::Simulator::recordInterpolationAlpha(step_result.alpha);
	physics::Simulator::syncRenderPoses();
	physics::stepDebris(step_result.steps);
	// TODO Is this class really needed?
	VoxelNode::deliverQueuedEvents();
	m_scheduler.runPhase(m_scheduler.schedule.post_physics, TickFunctionList::post_physics, "post_physics");

	m_scheduler.runPhase(m_scheduler.schedule.late_tick, TickFunctionList::late_tick, "late_tick");
}

void World::registerDependency(Node& from, Node& to) {
	instance->m_scheduler.registerDependency(from, to);
}

void World::unregisterDependency(Node& from, Node& to) {
	instance->m_scheduler.unregisterDependency(from, to);
}

void World::registerInteraction(Node& first, Node& second) {
	m_scheduler.registerInteraction(first, second);
}

void World::loadNode(UID uid) {
	ZoneScoped;
	ZoneNameF("World::loadNode(%s)", uid.get().c_str());
	TOAST_INFO("World", "Loading node {} from file", uid);

	// Load stages:
	//		1: get the node_file
	//		2: dispatch 1:
	//				- control block allocation
	//				- deserialize
	//		3: data structure building:
	//				- build tree structure
	//		4: dispatch 2:
	//				- init()

	auto future = std::async(std::launch::async, [uid]() {
#ifdef TRACY_ENABLE
		tracy::SetThreadName("World::loadNode worker");
#endif
		ZoneScoped;    // NOLINT
		ZoneNameF("World::loadNode(%s)::async", uid.get().c_str());

		auto node_file = assets::load<assets::Prefab>(uid);
		if (not node_file.hasValue()) {
			TOAST_ERROR("World", "Couldn't load Node {}", uid);
			return;
		}

		INodeOwner::InstantiateContext ctx;
		ctx.resolver = [](toast::UID id) { return assets::load<assets::Prefab>(id); };
		Box<Node> root = instance->instantiate(node_file, ctx);

		if (not root.exists()) {
			TOAST_ERROR("World", "Failed to instantiate Node {}", uid);
			return;
		}

		instance->m_scheduler.runLifecycle(*root, TickFunctionList::init);
		TOAST_TRACE("World", "Node {} ({}) finished loading", root->name(), root->uid());

		std::scoped_lock lock(instance->m.load_mutex);
		instance->trees.load_queue.emplace_back(std::move(root));
	});

	std::scoped_lock lock(instance->m.load_mutex);
	std::erase_if(instance->m.load_futures, [](std::future<void>& f) {
		return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
	});
	instance->m.load_futures.emplace_back(std::move(future));
}

void World::loadNode(std::string_view uri) {
	// just reroute to the actual loadNode() implementation
	auto id = assets::resolveURI(uri);

	// an unresolvable URI leaves the engine dereferencing an empty optional
	if (not id.has_value()) {
		TOAST_WARN("World", "Couldn't load Node {}", uri);
		return;
	}

	loadNode(*id);
}

void World::drainLoadQueue() {
	std::vector<Box<Node>> loaded;
	{
		std::scoped_lock lock(m.load_mutex);
		if (trees.load_queue.empty()) {
			return;
		}
		std::swap(loaded, trees.load_queue);
	}

	ZoneScoped;

	// Freshly loaded trees go to the cached list and are ready to be activated
	for (auto& root : loaded) {
		root->changeNodeState(NodeState::cached);
		TOAST_TRACE("World", "Node {} ({}) moved to cache", root->name(), root->uid());
		{
			const TreeWriteLock lock(this);
			trees.cached.emplace_back(std::move(root));
		}

		if (not trees.root.exists()) {
			TOAST_INFO("World", "Auto-activating first loaded scene {}", trees.cached.back()->uid());
			setRoot(*trees.cached.back());
		}
	}
}

void World::spawn(UID prefab, Node& parent) {
	ZoneScoped;
	TOAST_INFO("World", "Spawning prefab {} under {}", prefab, parent.name());

	Box<Node> parent_box = parent.box();
	auto future = std::async(std::launch::async, [prefab, parent_box]() {
#ifdef TRACY_ENABLE
		tracy::SetThreadName("World::spawn worker");
#endif
		ZoneScoped;    // NOLINT

		auto file = assets::load<assets::Prefab>(prefab);
		if (not file.hasValue()) {
			TOAST_ERROR("World", "Couldn't load prefab {} to spawn", prefab);
			return;
		}

		INodeOwner::InstantiateContext ctx;
		ctx.resolver = [](toast::UID id) { return assets::load<assets::Prefab>(id); };
		Box<Node> root = instance->instantiate(file, ctx);
		if (not root.exists()) {
			TOAST_ERROR("World", "Failed to instantiate prefab {} to spawn", prefab);
			return;
		}

		// spawned instances need a unique UID within the parent namespace
		// even if two copies of the same prefab are spawned concurrently
		generateUid(*root);
		instance->m_scheduler.runLifecycle(*root, TickFunctionList::init);
		root->changeNodeState(NodeState::cached);

		std::scoped_lock lock(instance->m.load_mutex);
		instance->m.spawn_queue.emplace_back(std::move(root), parent_box);
	});

	std::scoped_lock lock(instance->m.load_mutex);
	std::erase_if(instance->m.load_futures, [](std::future<void>& f) {
		return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
	});
	instance->m.load_futures.emplace_back(std::move(future));
}

void World::drainSpawnQueue() {
	std::vector<std::pair<Box<Node>, Box<Node>>> ready;
	{
		std::scoped_lock lock(m.load_mutex);
		if (m.spawn_queue.empty()) {
			return;
		}
		std::swap(ready, m.spawn_queue);
	}

	ZoneScoped;

	for (auto& [root, parent] : ready) {
		if (not parent.exists() || parent->m_state == NodeState::destroy) {
			TOAST_WARN("World", "Spawn target for {} no longer exists; dropping the spawn", root->name());
			continue;
		}

		// Keep the placement UID unique within the parents namespace
		while (findNode(root->uid(), &*parent).exists()) {
			generateUid(*root);
		}

		moveToChild(*root, *parent);
	}
}

auto World::findNode(const UID& uid, Node* scope) -> Box<Node> {
	ZoneScoped;

	const TreeReadLock lock(instance);
	Node* start = scope;
	if (not start) {
		if (not instance->trees.root.exists()) {
			return {};
		}
		start = &*instance->trees.root;
	}

	// Depth-first, but a nested instance root is opaque
	auto dfs = [&uid](this auto&& self, Node& n, bool is_scope_root) -> Box<Node> {
		if (n.uid().data() == uid.data()) {
			return n.box();
		}
		if (not is_scope_root && n.isInstanceRoot()) {
			return {};
		}
		for (auto& child : n.m_children) {
			if (auto found = self(*child, false)) {
				return found;
			}
		}
		return {};
	};

	return dfs(*start, true);
}

auto World::findNode(std::string_view path) -> Box<Node> {
	Box<Node> current;
	Node* scope = nullptr;    // first segment is resolved from the world root
	size_t start = 0;

	while (true) {
		size_t slash = path.find('/', start);
		std::string_view seg = path.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
		if (seg.empty()) {
			return {};
		}

		current = findNode(UID(UID::fromString(seg)), scope);
		if (not current.exists()) {
			return {};
		}
		scope = &*current;    // the next segment is scoped to this instance's interior

		if (slash == std::string_view::npos) {
			break;
		}
		start = slash + 1;
	}

	return current;
}

auto World::uidPath(const Node& node) -> std::string {
	const TreeReadLock lock(instance);
	const Node* root = instance->trees.root.exists() ? &*instance->trees.root : nullptr;

	std::vector<std::string> parts;
	for (const Node* n = &node; n != nullptr;) {
		if (n->isInstanceRoot()) {
			parts.push_back(n->uid().get());
		}
		if (n == root) {
			break;
		}
		Box<Node> parent = n->parentInternal();
		n = parent.exists() ? &*parent : nullptr;
	}
	std::ranges::reverse(parts);

	std::string result;
	for (size_t i = 0; i < parts.size(); ++i) {
		if (i != 0) {
			result += '/';
		}
		result += parts[i];
	}
	return result;
}

namespace {

enum class QueryRoot : uint8_t {
	self,
	prefab_root,
	world_root,
	global
};

struct ParsedQuery {
	QueryRoot root = QueryRoot::self;
	std::vector<std::string_view> segments;    // path after the namespace keyword
	bool valid = true;
};

auto parseQuery(std::string_view q) -> ParsedQuery {
	ParsedQuery out;

	// only node:// is accepted, any other URI scheme (asset://) is an error
	if (auto pos = q.find("://"); pos != std::string_view::npos) {
		if (q.substr(0, pos) != "node") {
			out.valid = false;
			return out;
		}
		q.remove_prefix(pos + 3);
	}

	std::vector<std::string_view> parts;
	size_t start = 0;
	while (start <= q.size()) {
		size_t slash = q.find('/', start);
		size_t len = (slash == std::string_view::npos) ? std::string_view::npos : slash - start;
		std::string_view seg = q.substr(start, len);
		if (not seg.empty()) {
			parts.push_back(seg);
		}
		if (slash == std::string_view::npos) {
			break;
		}
		start = slash + 1;
	}

	if (parts.empty()) {
		out.valid = false;
		return out;
	}

	size_t first = 0;
	if (parts[0] == "root") {
		out.root = QueryRoot::prefab_root;
		first = 1;
	} else if (parts[0] == "world") {
		out.root = QueryRoot::world_root;
		first = 1;
	} else if (parts[0] == "global") {
		out.root = QueryRoot::global;
		first = 1;
	}

	out.segments.assign(parts.begin() + first, parts.end());
	return out;
}

}

auto World::findScoped(Node& scope, std::string_view seg) -> Box<Node> {
	auto dfs = [&](this auto&& self, Node& n, bool is_scope_root) -> Box<Node> {
		if (n.name() == seg) {
			return n.box();
		}
		// Instances are opaque
		if (not is_scope_root && n.isInstanceRoot()) {
			return {};
		}
		for (auto& child : n.m_children) {
			if (auto found = self(*child, false)) {
				return found;
			}
		}
		return {};
	};

	return dfs(scope, true);
}

void World::searchScoped(Node& scope, std::string_view seg, std::vector<Box<Node>>& out) {
	auto dfs = [&](this auto&& self, Node& n) -> void {
		if (n.name() == seg) {
			out.emplace_back(n.box());
		}
		// search() is the general form, it crosses into prefab interiors
		for (auto& child : n.m_children) {
			self(*child);
		}
	};

	dfs(scope);
}

auto World::findFrom(const Node& origin, std::string_view query) -> Box<Node> {
	ZoneScoped;

	ParsedQuery pq = parseQuery(query);
	if (not pq.valid) {
		TOAST_ERROR("World", "Invalid node query \"{}\"", query);
		return {};
	}

	// The whole walk sees the tree as it is at one moment, and nothing in it asks for the lock again
	const TreeReadLock lock(this);

	// Resolve the starting scope from the namespace keyword
	// Same as Workspace::findFrom (editor play): "root" is the top of the tree, not the nearest prefab instance, and the
	// search goes into instances. Otherwise find("root/NavGrid") from inside an enemy prefab only searched the enemy
	std::vector<Node*> origins;
	switch (pq.root) {
		case QueryRoot::self: origins.push_back(const_cast<Node*>(&origin)); break;
		case QueryRoot::prefab_root: {
			const Node* top = &origin;
			while (top->m_parent.exists()) {
				top = &*top->m_parent;
			}
			origins.push_back(const_cast<Node*>(top));
			break;
		}
		case QueryRoot::world_root:
			if (trees.root.exists()) {
				origins.push_back(&*trees.root);
			}
			break;
		case QueryRoot::global:
			if (pq.segments.empty()) {
				TOAST_ERROR("World", "find(\"global\") is ambiguous; use search(\"global\") to list global nodes");
				return {};
			}
			for (auto& g : trees.global) {
				origins.push_back(&*g);
			}
			break;
	}

	// A bare keyword resolves to the scope node itself
	if (pq.segments.empty()) {
		return origins.empty() ? Box<Node> {} : origins.front()->box();
	}

	auto find_in = [](this auto&& self, Node& n, std::string_view seg) -> Box<Node> {
		if (n.name() == seg) {
			return n.box();
		}
		for (auto& child : n.m_children) {
			if (auto found = self(*child, seg)) {
				return found;
			}
		}
		return {};
	};

	for (Node* start : origins) {
		Node* scope = start;
		Box<Node> current;
		bool ok = true;
		for (std::string_view seg : pq.segments) {
			current = find_in(*scope, seg);
			if (not current.exists()) {
				ok = false;
				break;
			}
			scope = &*current;
		}
		if (ok) {
			return current;    // find() returns the first match
		}
	}

	return {};
}

auto World::findFrom(const Node& origin, const UID& uid) -> Box<Node> {
	ZoneScoped;

	// Scoped to the local root
	Box<Node> scope = const_cast<Node&>(origin).root();
	return findNode(uid, scope.exists() ? &*scope : const_cast<Node*>(&origin));
}

auto World::searchFrom(const Node& origin, std::string_view query) -> std::vector<Box<Node>> {
	ZoneScoped;

	ParsedQuery pq = parseQuery(query);
	if (not pq.valid) {
		TOAST_ERROR("World", "Invalid node query \"{}\"", query);
		return {};
	}

	std::vector<Box<Node>> out;

	// The whole walk sees the tree as it is at one moment, and nothing in it asks for the lock again
	const TreeReadLock lock(this);

	// "global" with no path lists the world global nodes
	if (pq.root == QueryRoot::global && pq.segments.empty()) {
		out.reserve(trees.global.size());
		for (auto& g : trees.global) {
			out.emplace_back(g);
		}
		return out;
	}

	std::vector<Node*> origins;
	switch (pq.root) {
		case QueryRoot::self: origins.push_back(const_cast<Node*>(&origin)); break;
		case QueryRoot::prefab_root: origins.push_back(&*origin.rootUnlocked()); break;
		case QueryRoot::world_root:
			if (trees.root.exists()) {
				origins.push_back(&*trees.root);
			}
			break;
		case QueryRoot::global:
			for (auto& g : trees.global) {
				origins.push_back(&*g);
			}
			break;
	}

	if (pq.segments.empty()) {
		for (Node* o : origins) {
			out.emplace_back(o->box());
		}
		return out;
	}

	for (Node* start : origins) {
		Node* scope = start;
		bool ok = true;
		for (size_t i = 0; i + 1 < pq.segments.size(); ++i) {
			Box<Node> step = findScoped(*scope, pq.segments[i]);
			if (not step.exists()) {
				ok = false;
				break;
			}
			scope = &*step;
		}
		if (ok) {
			searchScoped(*scope, pq.segments.back(), out);
		}
	}

	return out;
}

auto World::setRoot(Node& node) -> Box<Node> {
	return instance->swapRoot(node);
}

auto World::cacheNode(Node& node) -> Box<Node> {
	return instance->moveToCached(node);
}

auto World::root() -> Box<Node> {
	if (instance == nullptr) {
		return {};
	}
	const TreeReadLock lock(instance);
	return instance->trees.root;
}

auto World::findCached(std::string_view name) -> Box<Node> {
	ZoneScoped;

	const TreeReadLock lock(instance);
	for (const auto& node : instance->trees.cached) {
		if (node->name() == name) {
			return node;
		}
	}

	TOAST_TRACE("World", "Node {} not found in cached", name);
	return {};
}

void World::hotReload() {
	ZoneScoped;
	if (!instance) {
		return;
	}

	std::function<void(const Box<Node>&)> refresh_fn;
	refresh_fn = [&refresh_fn](const Box<Node>& box) -> void {
		if (!box.exists()) {
			return;
		}
		const_cast<Node&>(*box).refreshInfo();
		for (const auto& child : box->children()) {
			refresh_fn(child);
		}
	};

	if (instance->trees.root.exists()) {
		refresh_fn(instance->trees.root);
	}
	for (const auto& node : instance->trees.cached) {
		const_cast<Node&>(*node).refreshInfo();
	}
}

void World::hotReloadScripts(toast::UID script_uid) {
	if (!instance) {
		return;
	}
	// The world is one of the engine's node owners, so the caller already rebuilt its nodes; only the schedule is left.
	// A reload can add or remove Lua tick functions
	(void)script_uid;
	instance->computeDependencyGraph();
}

auto World::graphviz() -> std::string {
	return instance->dependencyGraphGraphviz();
}

void World::destroyNode(Node& node) {
	ZoneScoped;
	ZoneNameF("World::destroyNode(%s)", node.name().data());

	if (node.m_state != NodeState::cached) {
		TOAST_WARN("World", "Only cached nodes can be destroyed, {} ({}) is still in use", node.name(), node.uid());
		return;
	}

	{
		const TreeWriteLock lock(instance);
		std::erase(instance->trees.cached, node.box());
	}
	node.changeNodeState(NodeState::destroy);
	node.enabled(false);
	node.propagateCallTick(node.info(), TickFunctionList::destroy);
	instance->trees.destroy_queue.emplace_back(node.box());
	TOAST_TRACE("World", "Queued node {} ({}) for destruction", node.name(), node.uid());
}

void World::drainDestroyQueue() {
	std::vector<Box<Node>> doomed;
	std::swap(doomed, trees.destroy_queue);

	if (!doomed.empty()) {
		ZoneScopedN("World::drainDestroyQueue()");

		// Collect every node of every doomed tree
		std::vector<Node*> victims;
		auto collect = [&victims](this auto&& self, Node& node) -> void {
			victims.push_back(&node);
			for (auto& child : node.m_children) {
				self(*child);
			}
		};
		for (auto& root : doomed) {
			collect(*root);
		}
		doomed.clear();    // drop our own references before tearing the trees down

		std::unordered_set<const Node*> victim_set(victims.begin(), victims.end());

		// Scrub every edge that involves a victim from the dependency graph
		auto scrub = [&](std::unordered_map<Box<Node>, std::vector<Box<Node>>>& connections) {
			for (Node* victim : victims) {
				connections.erase(victim->box());
			}
			for (auto& [node, edges] : connections) {
				std::erase_if(edges, [&](const Box<Node>& edge) { return edge.exists() && victim_set.contains(&*edge); });
			}
		};
		{
			std::scoped_lock graph_lock(m_scheduler.graph_mutex);
			scrub(m_scheduler.graph.connections);
			scrub(m_scheduler.graph.inverse_connections);
			scrub(m_scheduler.interactions);
		}

		// Detach the tree structure so no victim holds a Box to another
		{
			const TreeWriteLock lock(this);
			for (Node* victim : victims) {
				victim->m_parent = {};
				victim->m_children.clear();
			}
		}
		for (Node* victim : victims) {
			victim->m_listener.reset();
		}

		// Free the nodes
		{
			std::scoped_lock lock(nodes_mutex);
			for (Node* victim : victims) {
				ControlBox* control = ControlBox::get(victim);
				const NodeInfo* info = victim->info();
				TOAST_TRACE("World", "Destroying node {} ({})", victim->name(), victim->uid());

				if (info && info->destroy) {
					info->destroy(victim);
				} else {
					delete victim;
				}
				releaseNode(*control);
			}
		}

		computeDependencyGraph();
	}

	reapTombstones();
}

void World::computeDependencyGraph() {
	ZoneScoped;

	std::vector<Box<Node>> all_nodes;
	{
		// Loader threads insert into m.nodes concurrently
		std::scoped_lock lock(nodes_mutex);
		forEachNode([&](const ControlBox& node) {
			if (!node.node || node.node->m_state == NodeState::destroy) {
				return;
			}
			all_nodes.emplace_back(node.node->box());
		});
	}

	m_scheduler.compute(all_nodes);
}

void World::applyActiveCamera() {
	renderer::setActiveCamera(activeRenderCamera());
}

auto World::swapRoot(Node& node) -> Box<Node> {
	ZoneScoped;
	ZoneNameF("World::swapRoot() [to %s]", node.name().data());

	if (node.m_type != NodeType::root) {
		TOAST_WARN("World", "You can only swap roots with a root node");
		return {};
	}

	// The world may be empty; in that case the node is simply promoted
	auto root_node = trees.root;

	switch (node.m_state) {
		case NodeState::root: TOAST_WARN("World", "Attempted to swap root with a node already in root"); return {};
		case NodeState::destroy:
		case NodeState::loading:
		case NodeState::null:
			TOAST_WARN("World", "Attempted to swap root with a not initialized node or one that is scheduled for destruction");
			return {};
		case NodeState::cached:
			if (root_node.exists()) {
				{
					const TreeWriteLock lock(this);
					std::ranges::replace(trees.cached, node.box(), root_node);
				}
				root_node->m_type = NodeType::root;    // world_root only exists in root and global
				root_node->changeNodeState(NodeState::cached);
				root_node->propagateCallTick(root_node->info(), TickFunctionList::end);
				root_node->enabled(false);
			} else {
				const TreeWriteLock lock(this);
				std::erase(trees.cached, node.box());
			}
			break;
		case NodeState::global:
			if (root_node.exists()) {
				{
					const TreeWriteLock lock(this);
					std::ranges::replace(trees.global, node.box(), root_node);
				}
				root_node->changeNodeState(NodeState::global);
			} else {
				const TreeWriteLock lock(this);
				std::erase(trees.global, node.box());
			}
			break;
	}

	// The old scene ended above, but its fragments, splits and debris belong to the simulator and outlive it
	if (root_node.exists()) {
		physics::Simulator::clearUnownedBodies();
	}

	node.m_type = NodeType::world_root;
	node.changeNodeState(NodeState::root);
	{
		const TreeWriteLock lock(this);
		trees.root = node.box();
	}

	computeDependencyGraph();

	m_scheduler.runLifecycle(node, TickFunctionList::begin);
	// A freshly loaded tree arrives already flagged enabled, where enabled(true) is a no-op and onEnable never runs
	if (node.m_local_enabled) {
		m_scheduler.runLifecycle(node, TickFunctionList::on_enable);
	} else {
		node.enabled(true);
	}
	event::send<event::RequestHierarchyUpdate>();    // TODO: should the world send this?
	TOAST_INFO("World", "Swapped root to {} ({})", node.name(), node.uid());

	return root_node;
}

auto World::moveToCached(Node& node) -> Box<Node> {
	ZoneScoped;
	ZoneNameF("World::moveToCached() [%s]", node.name().data());

	switch (node.m_state) {
		case NodeState::cached: TOAST_WARN("World", "Tried to move to cache a node already on cache"); return {};
		case NodeState::destroy:
		case NodeState::null:
		case NodeState::loading:
			TOAST_WARN("World", "Tried to move to cache a node that is not initialized or scheduled for destruction");
			return {};
		case NodeState::root:
			if (node.m_type == NodeType::world_root) {
				// Caching the active root leaves the world empty
				const TreeWriteLock lock(this);
				trees.root = {};
			} else {
				detachFromParent(node);
			}
			break;
		case NodeState::global:
			if (node.m_type == NodeType::world_root) {
				const TreeWriteLock lock(this);
				std::erase(trees.global, node.box());
			} else {
				detachFromParent(node);
			}
			break;
	}

	node.changeNodeState(NodeState::cached);
	node.enabled(false);
	node.propagateCallTick(node.info(), TickFunctionList::end);

	// ensure there is only root nodes or children nodes, no world_root
	// world_root only exists in global and root
	if (node.m_type == NodeType::world_root) {
		node.m_type = NodeType::root;
	}

	{
		const TreeWriteLock lock(this);
		trees.cached.emplace_back(node.box());
	}

	computeDependencyGraph();
	TOAST_TRACE("World", "Node {} ({}) moved to cache", node.name(), node.uid());
	return node.box();
}

auto World::moveToGlobal(Node& node) -> Box<Node> {
	ZoneScoped;
	switch (node.m_state) {
		case NodeState::root: TOAST_WARN("World", "Tried to move root to cached, consider using swapRoot() instead"); return {};
		case NodeState::global: TOAST_WARN("World", "Tried to move to global a Node that is already in global"); return {};
		case NodeState::destroy:
		case NodeState::null:
		case NodeState::loading:
			TOAST_WARN("World", "Tried to move to cache a node that is not initialized or scheduled for destruction");
			return {};
		case NodeState::cached: break;
	}

	if (node.m_type == NodeType::child) {
		TOAST_WARN("World", "Only Root nodes can be moved to global, {} is a children node", node.name());
		return {};
	}

	{
		const TreeWriteLock lock(this);
		std::erase(trees.cached, node.box());
	}

	node.m_type = NodeType::world_root;
	node.changeNodeState(NodeState::global);

	computeDependencyGraph();

	m_scheduler.runLifecycle(node, TickFunctionList::begin);
	if (node.m_local_enabled) {
		m_scheduler.runLifecycle(node, TickFunctionList::on_enable);
	} else {
		node.enabled(true);
	}
	{
		const TreeWriteLock lock(this);
		trees.global.emplace_back(node.box());
	}
	TOAST_TRACE("World", "Node {} ({}) moved to global", node.name(), node.uid());
	return node.box();
}

void World::detachFromParent(Node& node) {
	const TreeWriteLock lock(this);
	if (node.m_parent.exists()) {
		std::erase(node.m_parent->m_children, node.box());
	}
	node.m_parent = {};
}

auto World::moveToChild(Node& node, Node& parent) -> Box<Node> {
	ZoneScoped;
	if (parent.m_state != NodeState::root) {
		TOAST_WARN("World", "You can only move a node into one that is on the root");
		return {};
	}

	switch (node.m_state) {
		case NodeState::null:
		case NodeState::loading:
		case NodeState::destroy:
			TOAST_WARN("World", "Tried to move to cache a node that is not initialized or scheduled for destruction");
			return {};
		case NodeState::root:
			if (node.m_type == NodeType::world_root) {
				TOAST_WARN("World", "Tried to move root to cached, consider using swapRoot() instead");
				return {};
			}
			break;
		case NodeState::global:
		case NodeState::cached: break;
	}

	// Where the node comes from, looked at before the state below changes
	const NodeState previous_state = node.m_state;
	bool run_begin = false;

	node.changeNodeState(parent.m_state);

	// Leaving the old place and arriving in the new one is one step for whoever reads the tree meanwhile
	{
		const TreeWriteLock lock(this);
		if (node.m_parent.exists()) {
			std::erase(node.m_parent->m_children, node.box());
		} else if (previous_state == NodeState::global) {
			std::erase(trees.global, node.box());
		} else if (previous_state == NodeState::cached) {
			std::erase(trees.cached, node.box());
			run_begin = true;
		}
		parent.m_children.emplace_back(node.box());
		node.m_parent = parent;
	}

	computeDependencyGraph();

	if (run_begin) {
		m_scheduler.runLifecycle(node, TickFunctionList::begin);
		if (node.m_local_enabled) {
			m_scheduler.runLifecycle(node, TickFunctionList::on_enable);
		} else {
			node.enabled(true);
		}
	}
	TOAST_TRACE("World", "Moved node {} ({}) under {} ({})", node.name(), node.uid(), parent.name(), parent.uid());

	return node.box();
}

auto World::dependencyGraphGraphviz() const -> std::string {
	auto escape = [](std::string_view value) {
		std::string result;
		result.reserve(value.size());
		for (char c : value) {
			if (c == '\\' || c == '"') {
				result.push_back('\\');
			}
			result.push_back(c);
		}
		return result;
	};

	auto stage_name = [](std::string_view value) {
		std::string result;
		result.reserve(value.size());
		for (char c : value) {
			result.push_back(c == ' ' ? '_' : c);
		}
		return result;
	};

	std::ostringstream out;
	out << "digraph DependencyGraph {\n";
	out << "  rankdir=LR;\n";
	out << "  node [shape=box];\n";

	auto emit_stage = [&](std::string_view stage_label, const auto& stage_schedule) {
		std::unordered_map<std::size_t, std::string> node_ids;
		std::unordered_map<std::size_t, std::string> node_labels;
		std::unordered_map<std::size_t, Box<Node>> scheduled_nodes;

		auto register_node = [&](const Box<Node>& node) {
			auto key = node.rid();
			auto [id_it, inserted] = node_ids.try_emplace(key, stage_name(stage_label) + "_n" + std::to_string(node_ids.size()));
			if (inserted) {
				node_labels.emplace(key, std::string(node->name()));
				scheduled_nodes.emplace(key, node);
			}
			return id_it->second;
		};

		for (const auto& wave : stage_schedule) {
			for (const auto& item : wave) {
				std::visit(
				    [&](const auto& value) {
					    using T = std::decay_t<decltype(value)>;
					    if constexpr (std::is_same_v<T, Box<Node>>) {
						    register_node(value);
					    } else {
						    for (const auto& node : value.nodes) {
							    register_node(node);
						    }
					    }
				    },
				    item
				);
			}
		}

		out << "  subgraph cluster_" << stage_name(stage_label) << " {\n";
		out << "    label=\"" << escape(stage_label) << "\";\n";
		out << "    color=\"lightgrey\";\n";

		for (const auto& [rid, label] : node_labels) {
			out << "    " << node_ids.at(rid) << " [label=\"" << escape(label) << "\"];\n";
		}

		for (std::size_t wave_index = 0; wave_index < stage_schedule.size(); ++wave_index) {
			const auto& wave = stage_schedule[wave_index];
			out << "    subgraph cluster_" << stage_name(stage_label) << "_wave_" << wave_index << " {\n";
			out << "      label=\"wave " << wave_index << "\";\n";
			out << "      rank=same;\n";

			std::size_t scc_index = 0;
			for (const auto& item : wave) {
				std::visit(
				    [&](const auto& value) {
					    using T = std::decay_t<decltype(value)>;
					    if constexpr (std::is_same_v<T, Box<Node>>) {
						    out << "      " << node_ids.at(value.rid()) << ";\n";
					    } else {
						    auto current_scc_index = scc_index++;
						    out << "      subgraph cluster_" << stage_name(stage_label) << "_wave_" << wave_index << "_scc_"
						        << current_scc_index << " {\n";
						    out << "        label=\"SCC " << current_scc_index << "\";\n";
						    out << "        color=\"gold\";\n";
						    for (const auto& node : value.nodes) {
							    out << "        " << node_ids.at(node.rid()) << ";\n";
						    }
						    out << "      }\n";
					    }
				    },
				    item
				);
			}
			out << "    }\n";
		}

		for (const auto& [rid, node] : scheduled_nodes) {
			std::queue<Box<Node>> q;
			std::unordered_set<std::size_t> visited;
			std::unordered_set<std::size_t> connected;

			if (auto it = m_scheduler.graph.connections.find(node); it != m_scheduler.graph.connections.end()) {
				for (const auto& succ : it->second) {
					q.push(succ);
					visited.insert(succ.rid());
				}
			}

			while (!q.empty()) {
				Box<Node> curr = q.front();
				q.pop();

				auto curr_rid = curr.rid();
				if (scheduled_nodes.contains(curr_rid)) {
					if (connected.insert(curr_rid).second) {
						out << "    " << node_ids.at(rid) << " -> " << node_ids.at(curr_rid) << ";\n";
					}
				} else {
					if (auto it = m_scheduler.graph.connections.find(curr); it != m_scheduler.graph.connections.end()) {
						for (const auto& succ : it->second) {
							if (visited.insert(succ.rid()).second) {
								q.push(succ);
							}
						}
					}
				}
			}
		}

		out << "  }\n";
	};

	emit_stage("early_tick", m_scheduler.schedule.early_tick);
	emit_stage("tick", m_scheduler.schedule.tick);
	emit_stage("physics_tick", m_scheduler.schedule.physics_tick);
	emit_stage("post_physics", m_scheduler.schedule.post_physics);
	emit_stage("late_tick", m_scheduler.schedule.late_tick);

	out << "}\n";
	return out.str();
}

#pragma region TESTS

namespace _detail {

namespace {
auto testNodeInfos() -> std::unordered_map<const Node*, NodeInfo>& {
	static std::unordered_map<const Node*, NodeInfo> infos;
	return infos;
}
}

void WorldTestAccess::WorldDeleter::operator()(World* world) const noexcept {
	// A Box never frees its node, so nodes a test left behind would keep their script runtimes and Lua placements alive
	std::vector<Box<Node>> roots;
	{
		std::scoped_lock lock(world->nodes_mutex);
		world->forEachNode([&roots](const ControlBox& control) {
			if (control.node != nullptr && !control.node->m_parent.exists()) {
				roots.emplace_back(control.node->box());
			}
		});
	}
	world->trees = {};
	world->trees.destroy_queue = std::move(roots);
	world->drainDestroyQueue();
	delete world;
}

auto WorldTestAccess::createWorld() -> WorldPtr {
	// Calls a test left waiting hold on to its nodes, which point into the infos cleared below
	scripting::ScriptDispatch::clear();
	testNodeInfos().clear();
	return WorldPtr(new World());
}

auto WorldTestAccess::activeRenderCamera(World& world) -> Camera* {
	return world.activeRenderCamera();
}

auto WorldTestAccess::hasActiveCamera(World& world) -> bool {
	return world.activeCamera().exists();
}

auto WorldTestAccess::createNode(World& world, std::string_view name, NodeState state) -> Box<Node> {
	auto node = world.nodeAllocation();
	World::generateUid(*node);    // a node that lives in a tree has its own UID, lookups by UID need it
	node->m_name = name;
	node->m_state = state;
	node->m_type = NodeType::child;
	node->m_local_enabled = true;
	node->m_inherited_enabled = true;

	NodeInfo& info = testNodeInfos()[&*node];
	info.type = "test::Node";
	info.signals = nodeTypeInfo<toast::Node>()->signals;
	info.functions.list = TickFunctionList::none;
	node->m_info = &info;

	return node;
}

auto WorldTestAccess::createTypedNode(World& world, std::string_view type, std::string_view name) -> Box<Node> {
	auto node = world.nodeAllocation(type);
	node->m_name = name;
	node->m_state = NodeState::root;
	node->m_type = NodeType::child;
	node->m_local_enabled = true;
	node->m_inherited_enabled = true;
	return node;
}

void WorldTestAccess::callTick(Node& node, TickFunctionList stage) {
	node.callTick(node.info(), stage);
}

void WorldTestAccess::registerDependency(Node& from, Node& to) {
	World::instance->registerDependency(from, to);
}

void WorldTestAccess::addTickStage(Node& node, TickFunctionList stage) {
	// Test-only fabricated per-instance NodeInfo so the scheduler treats this node as participating
	// in stage since real nodes get their NodeInfo from the type registry instead
	NodeInfo& info = testNodeInfos()[&node];
	info.type = "test::Node";
	info.functions.list = info.functions.list | stage;
	node.m_info = &info;
}

void WorldTestAccess::setEnableCallback(Node& node, void (*callback)(void*)) {
	NodeInfo& info = testNodeInfos()[&node];
	info.type = "test::Node";
	info.functions.list = info.functions.list | TickFunctionList::on_enable;
	info.functions.on_enable = callback;
	node.m_info = &info;
}

void WorldTestAccess::setTickCallback(Node& node, void (*callback)(void*)) {
	NodeInfo& info = testNodeInfos()[&node];
	info.type = "test::Node";
	info.functions.list = info.functions.list | TickFunctionList::tick;
	info.functions.tick = callback;
	node.m_info = &info;
}

void WorldTestAccess::setStageCallback(Node& node, TickFunctionList stage, void (*callback)(void*)) {
	NodeInfo& info = testNodeInfos()[&node];
	info.type = "test::Node";
	info.functions.list = info.functions.list | stage;
	switch (stage) {
		case TickFunctionList::init: info.functions.init = callback; break;
		case TickFunctionList::begin: info.functions.begin = callback; break;
		case TickFunctionList::on_enable: info.functions.on_enable = callback; break;
		default: break;
	}
	node.m_info = &info;
}

void WorldTestAccess::runLifecycle(World& world, Node& root, TickFunctionList stage) {
	world.m_scheduler.runLifecycle(root, stage);
}

void WorldTestAccess::markEnabled(Node& node) {
	node.m_local_enabled = true;
	node.m_inherited_enabled = true;
}

void WorldTestAccess::propagateCallTick(Node& node, TickFunctionList stage) {
	node.propagateCallTick(node.info(), stage);
}

void WorldTestAccess::attachScript(Node& node, const assets::Handle<assets::Script>& script) {
	node.m_scripts.push_back(script);
	node.loadScripts();
}

void WorldTestAccess::attachScriptInGroup(Node& node, const assets::Handle<assets::Script>& script, uint64_t group) {
	node.m_script_group = group;
	attachScript(node, script);
}

void WorldTestAccess::applyLuaOverrides(
    World& world, Node& node, const assets::Prefab::BasicNode& data, const scripting::NodeResolver& find_node
) {
	world.applyLuaOverrides(node, data, find_node);
}

auto WorldTestAccess::tickSchedule(World& world) noexcept -> TickSchedule& {
	return world.m_scheduler.schedule;
}

auto WorldTestAccess::scheduler(World& world) noexcept -> TickScheduler& {
	return world.m_scheduler;
}

void WorldTestAccess::runTickFrame(World& world) {
	world.m_scheduler.run();
}

auto WorldTestAccess::dependencyGraph(World& world) noexcept -> World::DependencyGraph& {
	return world.m_scheduler.graph;
}

void WorldTestAccess::computeDependencyGraph(World& world) {
	world.computeDependencyGraph();
}

auto WorldTestAccess::instantiate(World& world, const assets::Handle<assets::Prefab>& file, INodeOwner::InstantiateContext& ctx)
    -> Box<Node> {
	return world.instantiate(file, ctx);
}

auto WorldTestAccess::changeField(Node& node, std::string_view name, const std::any& value) -> bool {
	const FieldInfo* field = node.info()->getField(name);
	if (field == nullptr || !field->set) {
		return false;
	}
	field->set(&node, value);
	node.onReflectedFieldChanged(field->name);
	if (field->name == "m_scripts") {
		node.reloadScripts();
	}
	return true;
}

auto WorldTestAccess::setScriptVar(Node& node, std::string_view path, const std::any& value) -> bool {
	if (node.scriptRuntime() == nullptr || !node.scriptRuntime()->setVarByPath(0, path, value)) {
		return false;
	}
	node.onScriptVarChanged(std::string("0:") + std::string(path));
	return true;
}

void WorldTestAccess::attachChild(Node& parent, Node& child) {
	child.m_parent = parent.box();
	parent.m_children.push_back(child.box());
}

auto WorldTestAccess::childrenOf(const Node& node) -> const std::vector<Box<Node>>& {
	return node.m_children;
}

auto WorldTestAccess::isPrefabInterior(const Node& node) -> bool {
	return node.m_prefab_interior;
}

void WorldTestAccess::initThreadPool() {
	static std::unique_ptr<ThreadPool> pool = ThreadPool::create();
	(void)pool;
}

void WorldTestAccess::setWorldRoot(World& world, Node& node) {
	world.trees.root = node.box();
}

auto WorldTestAccess::moveToChild(World& world, Node& node, Node& parent) -> Box<Node> {
	return world.moveToChild(node, parent);
}

auto WorldTestAccess::activateLoadedRoot(World& world, Node& node) -> Box<Node> {
	node.changeNodeState(NodeState::cached);
	world.trees.cached.emplace_back(node.box());
	return world.swapRoot(node);
}

void WorldTestAccess::initAssetManager(std::string_view assets_dir, std::string_view cache_dir) {
	static std::unique_ptr<assets::AssetManager> manager;

	std::filesystem::path assets_p {std::string(assets_dir)};
	std::filesystem::path cache_path {std::string(cache_dir)};
	assets::AssetManager::setPaths(
	    assets::Paths {
	      .project = assets_p,
	      .artworks = assets_p,
	      .cache = cache_path,
	      .saved = assets_p,
	      .core = assets_p,
	    }
	);
	assets::AssetManager::registerDatabase("assets", assets_p);

	if (not manager) {
		manager = std::make_unique<assets::AssetManager>();    // ctor reads the manifest with the paths above
	} else {
		manager->reloadManifest();
	}
}

void WorldTestAccess::waitForLoads(World& world) {
	for (auto& future : world.m.load_futures) {
		if (future.valid()) {
			future.wait();
		}
	}
}

void WorldTestAccess::drainLoadQueue(World& world) {
	world.drainLoadQueue();
}

auto WorldTestAccess::spawnSync(
    World& world, const assets::Handle<assets::Prefab>& file, Node& parent, INodeOwner::InstantiateContext& ctx
) -> Box<Node> {
	Box<Node> root = world.instantiate(file, ctx);
	if (not root.exists()) {
		return {};
	}
	World::generateUid(*root);
	root->changeNodeState(NodeState::cached);
	while (World::findNode(root->uid(), &parent).exists()) {
		World::generateUid(*root);
	}
	world.moveToChild(*root, parent);
	return root;
}

auto WorldTestAccess::dependencyGraphGraphviz(const World& world) -> std::string {
	return world.dependencyGraphGraphviz();
}

void WorldTestAccess::loadNode(toast::UID uid) {
	World::loadNode(uid);
}

auto WorldTestAccess::findCached(std::string_view name) -> Box<Node> {
	return World::findCached(name);
}

auto WorldTestAccess::findNode(const UID& uid, Node* scope) -> Box<Node> {
	return World::findNode(uid, scope);
}

auto WorldTestAccess::findNode(std::string_view path) -> Box<Node> {
	return World::findNode(path);
}

auto WorldTestAccess::uidPath(const Node& node) -> std::string {
	return World::uidPath(node);
}

}

#pragma endregion TESTS

}

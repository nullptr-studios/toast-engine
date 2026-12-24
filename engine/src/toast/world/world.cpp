/**
 * @file world.cpp
 * @ingroup api_world
 */

#include "world.hpp"

#include "tree_lock.hpp"
#include "world_events.hpp"

#include <sstream>
#include <toast/assets/asset_manager.hpp>
#include <toast/scripting/lua_state.hpp>
#include <toast/scripting/script_runtime.hpp>
#include <toast/uri_handler.hpp>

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

	// nodes die with the owner while their extensions are still loaded
	if (trees.root.exists()) {
		trees.destroy_queue.push_back(trees.root);
	}
	for (auto& global : trees.global) {
		trees.destroy_queue.push_back(global);
	}
	drainDestroyQueue();
	if (scripting::LuaState::exists()) {
		scripting::LuaState::get().collectGarbage();
	}

	TOAST_INFO("World", "Destroyed world");
}

void World::tick() {
	ZoneScoped;

	// structural changes first, while nothing ticks: free last frame's destroyed nodes, adopt finished loads, attach finished
	// spawns each of these may recompute the schedule before it's used below
	drainDestroyQueue();
	drainLoadQueue();
	drainSpawnQueue();
	// nodes spawned at runtime and dependencies added since the last frame (both may come from any
	// thread, mid-phase) only flag the schedule; this is the first point where nothing is ticking
	if (m_schedule_dirty.exchange(false, std::memory_order_relaxed)) {
		computeDependencyGraph();
	}

	// early_tick runs before the transform sync, so it's the place to move things that tick() should see moved
	m_scheduler.runPhase(m_scheduler.schedule.early_tick, TickFunctionList::early_tick, "early_tick");

	if (trees.root.exists()) {
		INodeOwner::updateTransforms(*trees.root);
	}
	for (auto& g : trees.global) {
		INodeOwner::updateTransforms(*g);
	}

	m_scheduler.runPhase(m_scheduler.schedule.tick, TickFunctionList::tick, "tick");
}

void World::fixedTick() {
	ZoneScoped;
	m_scheduler.runFixedTick();
}

void World::lateTick() {
	ZoneScoped;
	m_scheduler.runPhase(m_scheduler.schedule.late_fixed_tick, TickFunctionList::late_fixed_tick, "late_fixed_tick");
	m_scheduler.runPhase(m_scheduler.schedule.late_tick, TickFunctionList::late_tick, "late_tick");
}

void World::registerDependency(Node& from, Node& to) {
	// a new edge can move nodes between waves; rebuilt before the next frame's first phase
	if (instance->m_scheduler.registerDependency(from, to)) {
		instance->m_schedule_dirty.store(true, std::memory_order_relaxed);
	}
}

void World::unregisterDependency(Node& from, Node& to) {
	if (instance->m_scheduler.unregisterDependency(from, to)) {
		instance->m_schedule_dirty.store(true, std::memory_order_relaxed);
	}
}

void World::scheduleChanged() noexcept {
	m_schedule_dirty.store(true, std::memory_order_relaxed);
}

void World::registerInteraction(Node& first, Node& second) {
	m_scheduler.registerInteraction(first, second);
}

void World::loadNode(UID uid) {
	ZoneScoped;
	ZoneNameF("World::loadNode(%s)", uid.get().c_str());
	TOAST_INFO("World", "Loading node {} from file", uid);

	//		1: get the node_file
	//		2: dispatch 1:
	//				- control block allocation
	//				- deserialize
	//		3: data structure building:
	//				- build tree structure
	//		4: dispatch 2:
	//				- init()

	// everything heavy happens off the main thread: asset load, instantiate (which fans leaves out to the pool) and init
	// the finished tree only becomes visible to the main thread through load_queue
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

	// keep the future so the destructor can wait for it (a std::async future would block in its own destructor otherwise)
	// finished ones are pruned here rather than on a timer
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

	// the parent may have died while the spawn was building, and its UID must not collide with a sibling instance
	// spawned from the same prefab, so regenerate until it's unique under the parent
	for (auto& [root, parent] : ready) {
		if (not parent.exists() || parent->m_state == NodeState::destroy) {
			TOAST_WARN("World", "Spawn target for {} no longer exists; dropping the spawn", root->name());
			continue;
		}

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
	usize start = 0;

	while (true) {
		usize slash = path.find('/', start);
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
	for (usize i = 0; i < parts.size(); ++i) {
		if (i != 0) {
			result += '/';
		}
		result += parts[i];
	}
	return result;
}

auto World::findFrom(const Node& origin, std::string_view query) -> Box<Node> {
	ZoneScoped;

	NodeQuery pq = parseNodeQuery(query);
	if (not pq.valid) {
		TOAST_ERROR("World", "Invalid node query \"{}\"", query);
		return {};
	}

	// walk must not retake the lock
	const TreeReadLock lock(this);

	// root is the tree top not the nearest prefab instance
	// (search() uses the nearest instance root instead; the two disagree, see the notes on find vs search)
	std::vector<Node*> origins;
	switch (pq.root) {
		case NodeQuery::Root::self: origins.push_back(const_cast<Node*>(&origin)); break;
		case NodeQuery::Root::tree_root: {
			const Node* top = &origin;
			while (top->m_parent.exists()) {
				top = &*top->m_parent;
			}
			origins.push_back(const_cast<Node*>(top));
			break;
		}
		case NodeQuery::Root::scene_root:
			if (trees.root.exists()) {
				origins.push_back(&*trees.root);
			}
			break;
		case NodeQuery::Root::global:
			if (pq.segments.empty()) {
				TOAST_ERROR("World", "find(\"global\") is ambiguous; use search(\"global\") to list global nodes");
				return {};
			}
			for (auto& g : trees.global) {
				origins.push_back(&*g);
			}
			break;
	}

	if (pq.segments.empty()) {
		return origins.empty() ? Box<Node> {} : origins.front()->box();
	}
	return findPath(origins, pq.segments);
}

auto World::findFrom(const Node& origin, const UID& uid) -> Box<Node> {
	ZoneScoped;

	Box<Node> scope = const_cast<Node&>(origin).root();
	return findNode(uid, scope.exists() ? &*scope : const_cast<Node*>(&origin));
}

auto World::searchFrom(const Node& origin, std::string_view query) -> std::vector<Box<Node>> {
	ZoneScoped;

	NodeQuery pq = parseNodeQuery(query);
	if (not pq.valid) {
		TOAST_ERROR("World", "Invalid node query \"{}\"", query);
		return {};
	}

	std::vector<Box<Node>> out;

	// walk must not retake the lock
	const TreeReadLock lock(this);

	// "global" with no path lists the world global nodes
	if (pq.root == NodeQuery::Root::global && pq.segments.empty()) {
		out.reserve(trees.global.size());
		for (auto& g : trees.global) {
			out.emplace_back(g);
		}
		return out;
	}

	std::vector<Node*> origins;
	switch (pq.root) {
		case NodeQuery::Root::self: origins.push_back(const_cast<Node*>(&origin)); break;
		case NodeQuery::Root::tree_root: origins.push_back(&*origin.rootUnlocked()); break;
		case NodeQuery::Root::scene_root:
			if (trees.root.exists()) {
				origins.push_back(&*trees.root);
			}
			break;
		case NodeQuery::Root::global:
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
	searchPath(origins, pq.segments, out);
	return out;
}

auto World::setRoot(Node& node) -> Box<Node> {
	return instance->swapRoot(node);
}

auto World::cacheNode(Node& node) -> Box<Node> {
	return instance->moveToCached(node);
}

auto World::isAdvancing() noexcept -> bool {
	const TreeReadLock lock(this);
	return trees.root.exists() || !trees.global.empty();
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
	(void)script_uid;
	instance->computeDependencyGraph();
}

auto World::graphviz() -> std::string {
	// editor Play has no World, its PlayWorkspace runs its own scheduler
	return instance ? instance->dependencyGraphGraphviz() : TickScheduler::latestGraphviz();
}

void World::destroyNode(Node& node) {
	ZoneScoped;
	ZoneNameF("World::destroyNode(%s)", node.name().data());

	if (node.m_state != NodeState::cached) {
		TOAST_WARN("World", "Only cached nodes can be destroyed, {} ({}) is still in use", node.name(), node.uid());
		return;
	}

	// unlist it, mark the subtree dying (the scheduler skips it from now on), turn it off, run destroy() top-down,
	// and leave the actual delete to drainDestroyQueue() at the start of the next tick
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

		// step 1
		// flatten every doomed subtree into one list of raw pointers
		// parents before children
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

		// step 2
		// remove every edge that touches a victim
		// The graph holds Boxes, which would keep the control blocks referenced forever and leave dead entries in the next compute
		std::unordered_set<const Node*> victim_set(victims.begin(), victims.end());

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

		// step 3
		// cut the tree links (they're Boxes too) and drop listeners so no event lands on a dying node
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

		// step 4
		// delete through the type's generated destroyer (so the module that allocated it frees it) and mark the control block dead
		// every Box to the node reports exists() == false from here on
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

	// blocks whose last Box went away (now or in an earlier frame) are freed here
	reapTombstones();
}

void World::computeDependencyGraph() {
	ZoneScoped;

	std::vector<Box<Node>> all_nodes;
	{
		// loader threads insert into m.nodes concurrently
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

auto World::swapRoot(Node& node) -> Box<Node> {
	ZoneScoped;
	ZoneNameF("World::swapRoot() [to %s]", node.name().data());

	if (node.m_type != NodeType::root) {
		TOAST_WARN("World", "You can only swap roots with a root node");
		return {};
	}

	auto root_node = trees.root;

	// the old root takes the new root's slot
	// if the new one came from the cache, the old one goes into the cache (and is stopped: end, onDisable)
	// if it came from the global list, the old one becomes global and keeps running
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

	if (root_node.exists()) {
		event::send<event::SceneChanged>();
	}

	// install the new root, schedule it (state must be root first, compute ignores everything else), then start it
	// begin and onEnable go through runLifecycle so big scripted trees run their Lua in parallel by level
	node.m_type = NodeType::world_root;
	node.changeNodeState(NodeState::root);
	{
		const TreeWriteLock lock(this);
		trees.root = node.box();
	}

	computeDependencyGraph();

	m_scheduler.runLifecycle(node, TickFunctionList::begin);
	// loaded tree is already enabled so enabled(true) is a no-op
	if (node.m_local_enabled) {
		m_scheduler.runLifecycle(node, TickFunctionList::on_enable);
	} else {
		node.enabled(true);
	}
	event::send<event::HierarchyChanged>();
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

	// stop the tree
	// onDisable then end
	// enabled(false) also clears the node's own flag, so a tree that comes back
	// from the cache is re-enabled through enabled(true) rather than propagateEnable()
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
	{
		const TreeWriteLock lock(this);
		if (node.m_parent.exists()) {
			std::erase(node.m_parent->m_children, node.box());
		}
		node.m_parent = {};
	}
	// a detached Node3D stops following its old parent's transform
	INodeOwner::refreshTransformParents(node);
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

	// unlink from wherever the node was (a parent, the global list or the cache) and link under the new parent in one write-locked
	// step only a node coming out of the cache needs begin; live nodes keep their lifecycle
	const NodeState previous_state = node.m_state;
	bool run_begin = false;

	node.changeNodeState(parent.m_state);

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

	// the moved Node3Ds follow their new nearest Node3D ancestor
	// this also moves their tick dependency, so it has to happen before the schedule is rebuilt
	INodeOwner::refreshTransformParents(node);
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
	return m_scheduler.graphviz();
}

}

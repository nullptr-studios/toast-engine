/**
 * @file node_owner.cpp
 * @ingroup api_world
 */

#include "node_owner.hpp"

#include "missing_types.hpp"
#include "node.hpp"
#include "node_3d.hpp"
#include "tree_lock.hpp"
#include "wave_executor.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <future>
#include <toast/assets/asset_manager.hpp>
#include <toast/scripting/lua_state.hpp>
#include <toast/scripting/lua_value_codec.hpp>
#include <toast/scripting/script_runtime.hpp>
#include <toast/world/world_events.hpp>
#include <unordered_set>

namespace toast {

auto INodeOwner::parseNodeQuery(std::string_view query) -> NodeQuery {
	NodeQuery out;

	// only node:// is accepted, any other URI scheme (asset://) is an error
	if (auto pos = query.find("://"); pos != std::string_view::npos) {
		if (query.substr(0, pos) != "node") {
			out.valid = false;
			return out;
		}
		query.remove_prefix(pos + 3);
	}

	std::vector<std::string_view> parts;
	usize start = 0;
	while (start <= query.size()) {
		usize slash = query.find('/', start);
		usize len = (slash == std::string_view::npos) ? std::string_view::npos : slash - start;
		std::string_view seg = query.substr(start, len);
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

	usize first = 0;
	if (parts[0] == "root") {
		out.root = NodeQuery::Root::tree_root;
		first = 1;
	} else if (parts[0] == "world") {
		out.root = NodeQuery::Root::scene_root;
		first = 1;
	} else if (parts[0] == "global") {
		out.root = NodeQuery::Root::global;
		first = 1;
	}

	out.segments.assign(parts.begin() + first, parts.end());
	return out;
}

auto INodeOwner::findPath(std::span<Node* const> origins, std::span<const std::string_view> segments) -> Box<Node> {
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

	// resolve segment by segment, each one searched anywhere below the previous match (crossing prefab instances)
	// with several origins (global) the first origin where the whole path resolves wins
	for (Node* start : origins) {
		Node* scope = start;
		Box<Node> current;
		bool ok = true;
		for (std::string_view seg : segments) {
			current = find_in(*scope, seg);
			if (not current.exists()) {
				ok = false;
				break;
			}
			scope = &*current;
		}
		if (ok) {
			return current;
		}
	}
	return {};
}

void INodeOwner::searchPath(
    std::span<Node* const> origins, std::span<const std::string_view> segments, std::vector<Box<Node>>& out
) {
	// first match of one name below scope, not entering nested instances (scope itself may be one)
	auto find_scoped = [](this auto&& self, Node& n, std::string_view seg, bool is_scope_root) -> Box<Node> {
		if (n.name() == seg) {
			return n.box();
		}
		if (not is_scope_root && n.isInstanceRoot()) {
			return {};
		}
		for (auto& child : n.m_children) {
			if (auto found = self(*child, seg, false)) {
				return found;
			}
		}
		return {};
	};
	// every match of one name at or below scope; search() is the general form, so it crosses into instances
	auto search_all = [&out](this auto&& self, Node& n, std::string_view seg) -> void {
		if (n.name() == seg) {
			out.emplace_back(n.box());
		}
		for (auto& child : n.m_children) {
			self(*child, seg);
		}
	};

	// every segment but the last narrows the scope to one node, the last collects all matches below it
	for (Node* start : origins) {
		Node* scope = start;
		bool ok = true;
		for (usize i = 0; i + 1 < segments.size(); ++i) {
			Box<Node> step = find_scoped(*scope, segments[i], true);
			if (not step.exists()) {
				ok = false;
				break;
			}
			scope = &*step;
		}
		if (ok) {
			search_all(*scope, segments.back());
		}
	}
}

void INodeOwner::updateTransforms(Node& root) {
	ZoneScoped;

	// Walker
	// Depth-first walk that syncs every Node3D before its children, so children read a fresh parent matrix
	struct Walker {
		// syncs one node's local and world transforms
		static void updateNode3D(Node3D& n3d) { n3d.syncTransform(); }

		// syncs `node` if it's a Node3D, then recurses into its children
		static void walk(const Node& node) {
			if (auto* n3d = reflect_cast<Node3D>(const_cast<Node*>(&node))) {
				updateNode3D(*n3d);
			}
			for (const auto& child : node.children()) {
				walk(*child);
			}
		}
	};

	Walker::walk(root);
}

void INodeOwner::refreshTransformParents(Node& moved) {
	ZoneScoped;
	// depth-first, stopping at the first Node3D on each branch
	// below it the nearest Node3D ancestor is that node or one under it, and neither moved relative to the other
	std::vector<Box<Node>> pending {moved.box()};
	while (!pending.empty()) {
		Box<Node> node = std::move(pending.back());
		pending.pop_back();
		if (!node.exists()) {
			continue;
		}
		if (auto* n3d = reflect_cast<Node3D>(&*node)) {
			n3d->refreshTransformParent();
			continue;
		}
		const std::vector<Box<Node>>& children = node->children();
		pending.insert(pending.end(), children.begin(), children.end());
	}
}

void INodeOwner::syncListenerState() noexcept {
	const bool live = receivesEvents();
	std::scoped_lock lock(nodes_mutex);
	forEachNode([live](const _detail::ControlBox& control) {
		if (control.node != nullptr && control.node->m_listener) {
			control.node->m_listener->enabled(live);
		}
	});
}

namespace _detail {
/// The owner's container type; its node handles let a block leave the set without moving
using ControlBoxSet = std::unordered_set<_detail::ControlBox>;

// leaked on purpose boxes get released during static teardown
/// Guards g_orphaned_control_boxes
static auto& g_orphaned_control_boxes_mutex = *new std::mutex();    // NOLINT
/// Control blocks extracted from dead owners while Boxes still pointed at them
static auto& g_orphaned_control_boxes = *new std::vector<ControlBoxSet::node_type>();    // NOLINT
}

using namespace _detail;

INodeOwner::INodeOwner() = default;

INodeOwner::~INodeOwner() {
	// box control blocks must outlive the owner so they go to a graveyard
	std::scoped_lock lock(g_orphaned_control_boxes_mutex);

	// its events stop and it no longer participates in anything
	// step 1
	// nodes that outlive us (a derived owner leaked them) stop hearing events and forget their owner
	for (const auto& control : nodes) {
		if (control.node != nullptr) {
			if (control.node->m_listener) {
				control.node->m_listener->enabled(false);
			}
			control.node->m_owner = nullptr;
		}
	}

	// step 2
	// blocks still referenced by a Box are moved, without relocating, into the graveyard
	// the rest die with
	for (auto it = nodes.begin(); it != nodes.end();) {
		if (it->ref_count.load(std::memory_order_acquire) > 0) {
			g_orphaned_control_boxes.push_back(nodes.extract(it++));
		} else {
			++it;
		}
	}
}

void INodeOwner::reapOrphanedControlBoxes() noexcept {
	std::scoped_lock lock(g_orphaned_control_boxes_mutex);
	std::erase_if(g_orphaned_control_boxes, [](const ControlBoxSet::node_type& handle) {
		return handle.value().node == nullptr && handle.value().ref_count.load(std::memory_order_acquire) == 0;
	});
}

namespace _detail {
/**
 * @brief Returns the prefab a chunk instances, read from its `m_source_prefab` field
 * @param chunk A serialized node
 * @return The nested prefab's UID, or 0 for a plain node
 */
static auto referenceUid(const assets::Prefab::BasicNode& chunk) -> u64 {
	if (auto field = chunk.find("m_source_prefab")) {
		try {
			return field->as<toast::UID>().data();
		} catch (const std::bad_any_cast& e) { TOAST_ERROR("World", "Bad cast at {}: {}", chunk.name, e.what()); }
	}
	return 0;
}

/**
 * @brief Turns a stored chunk name back into a display name: underscores become spaces, one trailing space dropped
 * @param text For example `"Big_Crate"`
 * @return For example `"Big Crate"`
 */
static auto snakeToNormalCase(const std::string& text) -> std::string {
	if (text.empty()) {
		return "";
	}

	std::string result;

	for (char ch : text) {
		if (ch == '_') {
			result += ' ';
		} else {
			result += ch;
		}
	}

	// cleanup if theres trailing spaces
	if (!result.empty() && result.back() == ' ') {
		result.pop_back();
	}

	return result;
}
}

auto INodeOwner::requestRuntimeCreate(Node& parent, std::string_view type) -> Box<Node> {
	ZoneScoped;

	Box node = this->nodeAllocation(type);

	// scripts add children to one parent from many threads at once
	generateUid(node);
	{
		const TreeWriteLock lock(this);
		node->m_parent = parent;
		parent.m_children.emplace_back(node);
	}
	// the child joins its parent's tree state directly; there's no loading or cached step for runtime nodes
	node->m_state = parent.m_state;
	node->m_type = NodeType::child;
	node->m_inherited_enabled = parent.enabled();
	node->m_name = uniqueChildName(parent, stripNamespace(node->m_info->type));

	// whole lifecycle on the calling thread, so the caller gets a node that has already begun
	// m_local_enabled is set late on purpose
	// enabled(true) would be a no-op on an already-enabled flag and skip onEnable
	node->propagateCallTick(node->info(), TickFunctionList::init);
	node->propagateCallTick(node->info(), TickFunctionList::begin);
	node->m_local_enabled = true;
	node->propagateEnable();

	// the new node's tick functions aren't in the schedule yet
	scheduleChanged();
	event::send<event::HierarchyChanged>();
	TOAST_TRACE("World", "Spawned node in {}", parent.name());
	return node;
}

auto INodeOwner::requestRuntimeSpawn(Node& parent, UID uid) -> Box<Node> {
	ZoneScoped;

	auto file = assets::load<assets::Prefab>(uid);
	if (not file.hasValue()) {
		TOAST_ERROR("World", "Couldn't load prefab {} to spawn", uid);
		return {};
	}

	// instantiate a one-node wrapper prefab whose only node references the real prefab
	// That routes the spawn through the nested-instance path in instantiate(), which sets m_source_prefab,
	// marks the interior and runs cycle checks against the chain seeded from the parent's ancestors
	INodeOwner::InstantiateContext ctx;
	ctx.resolver = [](UID id) { return assets::load<assets::Prefab>(id); };
	seedPrefabContext(ctx, &parent);
	assets::Prefab wrapper;
	assets::Prefab::BasicNode reference = file->nodes.empty() ? assets::Prefab::BasicNode {} : file->nodes.front();
	reference.fields.clear();
	reference.groups.clear();
	reference.lua_vars.clear();
	reference.signals.clear();
	reference.fields.push_back({"m_source_prefab", FieldType::uid_t, false, uid});
	wrapper.nodes.push_back(std::move(reference));
	assets::Handle<assets::Prefab> wrapper_handle(&wrapper, UID(0), "");
	Box<Node> root = this->instantiate(wrapper_handle, ctx);
	if (not root.exists()) {
		TOAST_ERROR("World", "Failed to instantiate prefab {} to spawn", uid);
		return {};
	}

	// a fresh UID so two spawns of the same prefab under one parent stay distinguishable, then link under the lock
	root->m_uid.generate();
	{
		const TreeWriteLock lock(this);
		root->m_parent = parent;
		parent.m_children.emplace_back(root);
	}
	// the instance takes the parent's tree state (loaded, cached...) along with the parent
	root->changeNodeState(parent.m_state);
	root->m_type = NodeType::root;
	root->m_inherited_enabled = parent.enabled();

	root->propagateCallTick(root->info(), TickFunctionList::init);
	root->propagateCallTick(root->info(), TickFunctionList::begin);
	root->m_local_enabled = true;
	root->propagateEnable();

	scheduleChanged();
	event::send<event::HierarchyChanged>();
	TOAST_TRACE("World", "Spawned node {} in {}", root->name(), parent.name());
	return root;
}

auto INodeOwner::requestRuntimeSpawn(Node& parent, std::string_view uri) -> Box<Node> {
	auto uid = assets::resolveURI(uri);
	if (not uid.has_value()) {
		TOAST_WARN("World", "Couldn't find file {} to do runtime spawn", uri);
		return {};
	}

	return requestRuntimeSpawn(parent, *uid);
}

void INodeOwner::generateUid(Node& node) {
	node.m_uid.generate();
}

auto INodeOwner::stripNamespace(std::string_view type) -> std::string_view {
	auto pos = type.rfind("::");
	return pos == std::string_view::npos ? type : type.substr(pos + 2);
}

auto INodeOwner::uniqueChildName(const Node& parent, std::string_view base) -> std::string {
	const TreeReadLock lock(parent);
	auto is_digits = [](std::string_view s) {
		return not s.empty() && s.size() < 10 && std::ranges::all_of(s, [](char c) { return c >= '0' && c <= '9'; });
	};

	// split a trailing " <number>" off so "Crate 4" continues at 5 instead of becoming "Crate 4 2"
	std::string_view stem = base;
	int start_n = 2;
	if (auto pos = base.rfind(' '); pos != std::string_view::npos && is_digits(base.substr(pos + 1))) {
		stem = base.substr(0, pos);
		start_n = std::stoi(std::string {base.substr(pos + 1)}) + 1;
	}

	// one pass over the siblings: is the base itself taken, and which "<stem> <n>" numbers are.
	// Probing candidates one by one against every sibling made filling a parent cubic
	bool base_taken = false;
	std::unordered_set<int> used;
	for (const Box<Node>& c : parent.children()) {
		std::string_view name = c->name();
		if (name == base) {
			base_taken = true;
		}
		if (name.size() > stem.size() + 1 && name.starts_with(stem) && name[stem.size()] == ' ') {
			if (auto suffix = name.substr(stem.size() + 1); is_digits(suffix)) {
				used.insert(std::stoi(std::string {suffix}));
			}
		}
	}

	if (not base_taken) {
		return std::string {base};
	}
	int n = start_n;
	while (used.contains(n)) {
		++n;
	}
	return std::string {stem} + ' ' + std::to_string(n);
}

auto INodeOwner::nodeAllocation(std::string_view type) noexcept -> Box<Node> {
	ZoneScoped;

	const NodeInfo* info = NodeRegistry::reflect(type);

	if (!info) {
		TOAST_TRACE("World", "No loaded module provides {}, it is loaded as toast::Node", type);
		info = NodeRegistry::reflect("toast::Node");
	}

	// the generated constructor allocates inside the module that owns the type, which matters for hot reload
	Node* raw_node = (info && info->construct) ? info->construct() : new Node();

	// emplace builds the ControlBox in place; its constructor points the node's own Box at it
	{
		std::scoped_lock lock(nodes_mutex);
		auto [it, result] = nodes.emplace(raw_node);
		TOAST_ASSERT(result, "World", "Node allocation failed");
	}
	raw_node->m_info = info;     // attach reflection data
	raw_node->m_reflect_type_name = info ? info->type : std::string_view {"toast::Node"};
	raw_node->m_owner = this;    // attach owner ptr

	return raw_node->box();
}

auto INodeOwner::nodeAllocation(const assets::Prefab::BasicNode& node_data, u64 script_group, bool build_scripts) noexcept
    -> Box<Node> {
	std::string type = node_data.type;
	const bool missing = !type.empty() && NodeRegistry::reflect(type) == nullptr;
	auto box = nodeAllocation(type);
	if (missing) {
		box->m_missing_chunk = std::make_shared<const assets::Prefab::BasicNode>(node_data);
		world::recordMissingType(type);
	}
	applyFields(*box, node_data);
	box->m_script_group = script_group;
	if (build_scripts) {
		box->loadScripts();
	}
	return box;
}

void INodeOwner::applyFields(Node& node, const assets::Prefab::BasicNode& data) {
	ZoneScoped;

	std::string proper_name = snakeToNormalCase(data.name);
	node.name(proper_name);
	applyFieldValues(node, data);
}

void INodeOwner::applyInteriorOverrides(Node& instance_root, const assets::Prefab::BasicNode& chunk) {
	ZoneScoped;
	// UIDs inside a nested prefab aren't unique (it can contain two instances of the same thing), so each override
	// names its target by UID plus occurrence: the n-th node with that UID in depth-first order
	for (const auto& entry : chunk.interior) {
		Node* target = nullptr;
		u32 skipped = 0;
		auto find = [&](this auto&& self, Node& node) -> void {
			for (auto& child : node.m_children) {
				if (target != nullptr) {
					return;
				}
				if (child->uid().data() == entry.target.data() && skipped++ == entry.occurrence) {
					target = &*child;
					return;
				}
				self(*child);
			}
		};
		find(instance_root);
		if (target == nullptr) {
			continue;
		}
		assets::Prefab::BasicNode values;
		values.fields = entry.fields;
		applyFieldValues(*target, values);
	}
}

void INodeOwner::applyFieldValues(Node& node, const assets::Prefab::BasicNode& data) {
	ZoneScoped;
	const NodeInfo* info = node.info();
	if (not info) {
		return;
	}

	// base types first, so a derived field with the same name wins
	info->forEachBaseType([&](const NodeInfo& level) {
		for (const auto& f : level.all_fields) {
			// the instance link is handled by instantiate(), never by a plain field write
			if (f.name == "m_source_prefab") {
				continue;
			}

			auto f_data = data.find(f.name);
			if (not f_data.has_value()) {
				continue;
			}

			// NoSerialize here also keeps older files containing those fields safe to load
			if (f.hasAttribute("ReadOnly") || f.hasAttribute("NoSerialize")) {
				continue;
			}

			if (not f.set) {
				TOAST_WARN("World", "No valid set function found for {}", f.name);
				continue;
			}

			f.set(&node, f_data->value);
		}
	});

	// editing leaves scales like 1.00013 and voxels need unit scale
	if (auto* node_3d = reflect_cast<Node3D>(&node)) {
		for (int axis = 0; axis < 3; ++axis) {
			const float value = node_3d->scale[axis];
			const float whole = std::round(value);
			const float rounded = std::abs(value - whole) < 1.0e-3f ? whole : std::round(value * 1000.0f) / 1000.0f;
			if (rounded != 0.0f) {
				node_3d->scale[axis] = rounded;
			}
		}
	}
}

void INodeOwner::applyLuaOverrides(Node& node, const assets::Prefab::BasicNode& data, const scripting::NodeResolver& find_node) {
	ZoneScoped;
	if (data.lua_vars.empty()) {
		return;
	}
	scripting::ScriptRuntime* rt = node.scriptRuntime();
	if (!rt) {
		return;
	}

	for (const auto& ov : data.lua_vars) {
		const usize colon = ov.path.find(':');
		usize instance = 0;
		if (colon == std::string::npos || std::from_chars(ov.path.data(), ov.path.data() + colon, instance).ec != std::errc {}) {
			TOAST_WARN("World", "Prefab lua_var override: malformed path '{}' on '{}'", ov.path, data.name);
			continue;
		}
		const std::string_view var_path = std::string_view(ov.path).substr(colon + 1);

		const scripting::ScriptSchema* schema = rt->instanceSchema(instance);
		const scripting::LuaVarDesc* desc = schema != nullptr ? schema->find(var_path) : nullptr;
		if (desc == nullptr) {
			continue;    // script no longer declares this var, skip
		}

		std::any value = scripting::parseLuaValue(*desc, ov.value, find_node);
		if (value.has_value()) {
			rt->setVarByPath(instance, var_path, value);
		} else {
			TOAST_WARN("World", "Prefab lua_var override: couldn't parse '{}' for '{}'", ov.value, ov.path);
		}
	}
}

auto INodeOwner::buildTree(std::vector<Box<Node>>&& built_nodes, const assets::Handle<assets::Prefab>& file) -> Box<Node> {
	ZoneScoped;

	// pass 0: index every node by UID. Every later pass resolves references through this map, so references can only
	// point inside this prefab (nested instance roots are in it, their interiors aren't)
	std::unordered_map<u64, Box<Node>> uid_map;
	uid_map.reserve(built_nodes.size());
	for (auto& node : built_nodes) {
		auto [it, inserted] = uid_map.emplace(node->uid().data(), node);
#ifndef NDEBUG
		if (not inserted) {
			TOAST_WARN(
			    "World",
			    "Duplicate UID {} within a single prefab ({} and {}); keeping the first",
			    node->uid(),
			    it->second->name(),
			    node->name()
			);
		}
#endif
	}

	Box<Node> root;

	// pass 1
	// link parents and children in file order (children end up in the order they were saved), apply Lua
	// overrides now that node references can resolve, and pick the parentless node as the root
	// a parent UID that isn't in the map makes the node a second root; the last one wins and debug builds warn
	for (usize i = 0; i < built_nodes.size(); ++i) {
		auto& node = built_nodes[i];
		const auto& data = file->nodes[i];

		auto parent_field = data.find("m_parent");
		bool has_parent = false;

		if (parent_field.has_value()) {
			try {
				UID parent_uid = parent_field->as<UID>();

				auto it = uid_map.find(parent_uid.data());
				if (it != uid_map.end()) {
					node->m_parent = it->second;
					it->second->m_children.emplace_back(node);
					has_parent = true;
				}
			} catch (const std::bad_any_cast&) {
				TOAST_WARN("World", "Cast to UID of field Parent in {} failed, treating as Root", data.name);
			}
		}

		applyLuaOverrides(*node, data, [&uid_map](std::string_view uid_text) -> Box<Node> {
			if (uid_text.empty()) {
				return {};
			}
			const u64 id = UID::fromString(std::string(uid_text));
			if (id == 0) {
				return {};
			}
			auto it = uid_map.find(id);
			return it != uid_map.end() ? it->second : Box<Node> {};
		});

		node->m_type = node->isInstanceRoot() || !has_parent ? NodeType::root : NodeType::child;

		if (not has_parent) {
#ifndef NDEBUG
			if (root.exists()) {
				TOAST_WARN("World", "Multiple rootless built_nodes in Prefab ({} and {}), keeping the last one", root->name(), data.name);
			}
#endif
			root = node;
		}
	}

	// pass 2
	// Box<T> fields were saved as UIDs; turn each into a Box to the node it names
	// applyFieldValues() skipped them because the targets didn't exist yet
	for (usize i = 0; i < built_nodes.size(); ++i) {
		const NodeInfo* info = built_nodes[i]->info();
		if (not info) {
			continue;
		}
		const auto& data = file->nodes[i];
		info->forEachBaseType([&](const NodeInfo& level) {
			for (const auto& field : level.all_fields) {
				if (not field.isNodeReference() || not field.set || field.name == "m_parent" || field.hasAttribute("ReadOnly") ||
				    field.hasAttribute("NoSerialize")) {
					continue;
				}

				const auto stored = data.find(field.name);
				const auto* uid = stored.has_value() ? std::any_cast<UID>(&stored->value) : nullptr;
				if (uid == nullptr || uid->data() == 0) {
					continue;
				}

				const auto target = uid_map.find(uid->data());
				if (target == uid_map.end()) {
					TOAST_WARN(
					    "World",
					    "Field '{}' of '{}' references UID {} which is not in this prefab",
					    field.name,
					    built_nodes[i]->name(),
					    *uid
					);
					continue;
				}
				field.set(&*built_nodes[i], std::any {target->second});
			}
		});
	}

	// signals restored after every node is allocated and indexed
	for (usize i = 0; i < built_nodes.size(); ++i) {
		auto& node = built_nodes[i];
		const auto& data = file->nodes[i];
		const NodeInfo* info = node->info();
		if (!info) {
			continue;
		}

		// pass 3
		// each saved signal is either a reflected C++ signal, a signal declared by one of the node's scripts, or neither (the type
		// changed) Unknown ones are kept dormant so saving doesn't lose them
		for (const auto& signal_data : data.signals) {
			const SignalInfo* signal = info->getSignal(signal_data.name);
			if (!signal || !signal->connect) {
				auto* runtime = node->scriptRuntime();
				if (runtime) {
					const auto lua_names = runtime->luaSignals();
					if (std::ranges::find(lua_names, signal_data.name) != lua_names.end()) {
						for (const auto& connection : signal_data.connections) {
							auto target = uid_map.find(connection.target.data());
							if (target == uid_map.end()) {
								TOAST_WARN(
								    "World",
								    "Prefab signal '{}' on '{}' references missing UID {}",
								    signal_data.name,
								    node->name(),
								    connection.target
								);
								continue;
							}
							(void)runtime->connectLuaSignal(signal_data.name, *target->second, connection.function, true, connection.bindings);
						}
						continue;
					}
				}
				TOAST_WARN("World", "Prefab signal '{}' is not available on node '{}'", signal_data.name, node->name());
				node->m_dormant_signals.push_back(signal_data);
				continue;
			}
			for (const auto& connection : signal_data.connections) {
				auto target = uid_map.find(connection.target.data());
				if (target == uid_map.end()) {
					TOAST_WARN(
					    "World", "Prefab signal '{}' on '{}' references missing UID {}", signal_data.name, node->name(), connection.target
					);
					continue;
				}
				if (!signal->connect(
				        &*node, *target->second, connection.function, signals::ConnectionSource::editor, true, connection.bindings
				    )) {
					TOAST_WARN(
					    "World", "Prefab signal '{}' on '{}' could not connect to '{}'", signal_data.name, node->name(), connection.function
					);
				}
			}
		}
	}

#ifndef NDEBUG
	if (not root.exists()) {
		TOAST_ERROR("World", "Prefab contains no rootless node, the loaded tree has no root");
	}
#endif

	// pass 4
	// m_local_enabled came from the file; derive every node's inherited flag top-down from it
	if (root.exists()) {
		auto propagate_inherited = [](this auto&& self, Node& n, bool inherited) -> void {
			n.m_inherited_enabled = inherited;
			for (auto& child : n.m_children) {
				self(*child, n.enabled());
			}
		};
		propagate_inherited(*root, true);
	}

	if (root.exists()) {
		TOAST_TRACE("World", "Built tree {} ({}) with {} built_nodes", root->name(), root->uid(), built_nodes.size());
	}
	return root;
}

void INodeOwner::seedPrefabContext(InstantiateContext& context, const Node* parent) const {
	if (owningPrefabUid().data() != 0) {
		context.asset_chain.push_back(owningPrefabUid().data());
	}
	const TreeReadLock lock(parent != nullptr ? parent->owner() : nullptr);
	for (const Node* n = parent; n; n = n->m_parent.exists() ? &*n->m_parent : nullptr) {
		if (n->sourcePrefab().uid().data() != 0) {
			context.asset_chain.push_back(n->sourcePrefab().uid().data());
		}
	}
}

void INodeOwner::buildLeaves(
    const assets::Handle<assets::Prefab>& file, u64 group, const std::vector<usize>& leaf_slots, std::vector<Box<Node>>& slots
) {
	ZoneScoped;

	if (leaf_slots.empty()) {
		return;
	}

	// pass 1
	// allocate and deserialize every leaf as its own job (no interpreters involved, so any thread can take any job)
	// script runtimes are deferred, except that script-less nodes finish their load right here
	{
		ZoneScopedN("Allocate leaves");    // NOLINT
		std::vector<_detail::WaveJob> jobs(leaf_slots.size());
		for (usize k = 0; k < jobs.size(); ++k) {
			jobs[k].items = {k};
		}
		auto allocate = [&](usize k) {
			const usize slot = leaf_slots[k];
			Box<Node> node = nodeAllocation(file->nodes[slot], group, false);
			if (node->m_scripts.empty()) {
				node->loadScripts();    // nothing to build, but the node hears about it like it always did
				node->callTick(node->info(), TickFunctionList::load);
				node->m_state = NodeState::loading;
			}
			slots[slot] = std::move(node);
		};
		_detail::runJobs(jobs, jobs.size(), allocate, {.non_blocking = false, .label = "Allocate leaves"});
	}

	// pass 2
	// place every scripted node on an interpreter (the placement is sticky per group) and make one job per interpreter
	// Building a runtime runs Lua, and one interpreter must never be entered by two threads
	std::vector<usize> scripted;    // positions in leaf_slots
	std::vector<_detail::WaveJob> jobs;
	std::unordered_map<usize, usize> job_of_interpreter;
	for (usize k = 0; k < leaf_slots.size(); ++k) {
		Node& node = *slots[leaf_slots[k]];
		if (node.m_scripts.empty()) {
			continue;
		}
		const usize interpreter = scripting::LuaState::get().assign(group);
		node.m_script_vm = interpreter;
		const auto [job, inserted] = job_of_interpreter.try_emplace(interpreter, jobs.size());
		if (inserted) {
			jobs.push_back(_detail::WaveJob {.items = {}, .interpreters = {interpreter}});
		}
		jobs[job->second].items.push_back(scripted.size());
		scripted.push_back(k);
	}
	if (scripted.empty()) {
		return;
	}

	// biggest jobs first so the longest serial chain starts earliest
	std::ranges::stable_sort(jobs, [](const _detail::WaveJob& lhs, const _detail::WaveJob& rhs) {
		return lhs.items.size() > rhs.items.size();
	});

	ZoneNamedN(build_zone, "Build scripts", true);    // NOLINT
	auto build = [&](usize item) {
		Node& node = *slots[leaf_slots[scripted[item]]];
		node.loadScripts();
		node.callTick(node.info(), TickFunctionList::load);
		node.m_state = NodeState::loading;
	};
	_detail::runJobs(jobs, scripted.size(), build, {.non_blocking = false, .label = "Build scripts"});
}

auto INodeOwner::instantiate(const assets::Handle<assets::Prefab>& file, InstantiateContext& ctx) -> Box<Node> {
	ZoneScoped;

	if (not file.hasValue()) {
		TOAST_ERROR("World", "Cannot instantiate an unresolved prefab {}", file.uid());
		return {};
	}

	// the chain is the stack of prefabs being expanded; a nested reference to anything on it is a cycle
	ctx.asset_chain.push_back(file.uid().data());

	// a top-level instance gets a new script group, and so does each instance directly inside it (set below before recursing)
	// anything nested deeper shares its parent instance's group
	// sparate instances spread across interpreters while one instance's nodes stay together
	const bool top_level = !ctx.nested;
	const u64 group = top_level ? scripting::LuaState::newGroup() : ctx.script_group;

	// deserialize + run the pre-tick lifecycle, then mark as loading
	auto alloc_leaf = [this, group](const assets::Prefab::BasicNode& chunk) -> Box<Node> {
		Box<Node> node = nodeAllocation(chunk, group);
		node->callTick(node->info(), TickFunctionList::load);
		node->m_state = NodeState::loading;
		return node;
	};

	auto make_unresolved = [&](const assets::Prefab::BasicNode& chunk, u64 ref_uid) -> Box<Node> {
		Box<Node> node = alloc_leaf(chunk);
		node->m_unresolved_chunk = std::make_shared<const assets::Prefab::BasicNode>(chunk);
		UID uid {ref_uid};
		std::string uri = assets::AssetManager::getURI(uid);
		node->m_source_prefab = assets::Handle<assets::Prefab>(nullptr, uid, uri);
		return node;
	};

	// slots[i] receives the node built from file->nodes[i]; buildTree() relies on that index match
	std::vector<Box<Node>> slots(file->nodes.size());
	std::vector<usize> leaf_slots;

	// threads owning an interpreter must not wait on pool jobs
	const bool build_inline = ThreadPool::onWorkerThread() || scripting::LuaState::ownsAnyState();

	for (usize i = 0; i < file->nodes.size(); ++i) {
		const assets::Prefab::BasicNode* chunk = &file->nodes[i];
		u64 ref_uid = referenceUid(*chunk);

		if (ref_uid == 0) {
			if (build_inline) {
				slots[i] = alloc_leaf(*chunk);
			} else {
				leaf_slots.push_back(i);    // built together on the thread pool once the nested instances are in
			}
			continue;
		}

		// expand a nested instance synchronously on this thread
		bool cycle = std::ranges::find(ctx.asset_chain, ref_uid) != ctx.asset_chain.end();
		assets::Handle<assets::Prefab> sub = cycle ? assets::Handle<assets::Prefab> {} : ctx.resolver(toast::UID(ref_uid));

		if (cycle or not sub.hasValue()) {
			TOAST_ERROR(
			    "World",
			    "Could not instantiate nested prefab {} ({}); keeping reference unresolved",
			    toast::UID(ref_uid),
			    cycle ? "cycle detected" : "asset missing"
			);
			slots[i] = make_unresolved(*chunk, ref_uid);
			if (cycle) {
				slots[i]->m_recursive_prefab = true;
				slots[i]->addInspectorMessage({
				  .severity = NodeMessage::error,
				  .id = 0,
				  .text = "Cannot have prefab inside itself",
				});
				TOAST_ERROR("World", "Cannot have prefab inside itself");
			}
			continue;
		}

		// recurse with the context switched to nested mode, then restore it for the next chunk
		const bool outer_nested = ctx.nested;
		const u64 outer_group = ctx.script_group;
		ctx.nested = true;
		ctx.script_group = top_level ? scripting::LuaState::newGroup() : group;
		Box<Node> sub_root = instantiate(sub, ctx);
		ctx.nested = outer_nested;
		ctx.script_group = outer_group;
		if (not sub_root.exists()) {
			slots[i] = make_unresolved(*chunk, ref_uid);
			continue;
		}

		// the outer chunk's values override the nested prefab's root (and, through interior overrides, its inside)
		// Remember the scripts first to tell whether the override replaced them
		const std::vector<assets::Handle<assets::Script>> prefab_scripts = sub_root->m_scripts;
		applyFields(*sub_root, *chunk);
		applyInteriorOverrides(*sub_root, *chunk);

		// applyFields only writes m_scripts; an instance that overrides its root's scripts needs that runtime built here,
		// or its scripts never run and buildTree has nowhere to put its lua overrides
		const bool scripts_overridden =
		    !std::ranges::equal(prefab_scripts, sub_root->m_scripts, [](const auto& lhs, const auto& rhs) {
			    return lhs.uid().data() == rhs.uid().data();
		    });
		if (scripts_overridden) {
			// catches the new scripts up to the node's lifecycle, so their load() runs without repeating the native one
			sub_root->reloadScripts();
		}
		sub_root->m_source_prefab = sub;

		auto mark_interior = [](this auto&& self, Node& n) -> void {
			for (auto& child : n.m_children) {
				child->m_prefab_interior = true;
				self(*child);
			}
		};
		mark_interior(*sub_root);

		slots[i] = sub_root;
	}

	// nested instances are done; now the plain nodes in bulk, then link everything
	buildLeaves(file, group, leaf_slots, slots);

	Box<Node> root = buildTree(std::move(slots), file);

	if (root.exists() && root->m_source_prefab.uid().data() == 0 && file.uid().data() != 0) {
		root->m_source_prefab = file;
	}

	ctx.asset_chain.pop_back();
	return root;
}

void INodeOwner::releaseNode(_detail::ControlBox& control) noexcept {
	control.node = nullptr;
	tombstones++;
}

void INodeOwner::reapTombstones() noexcept {
	if (tombstones == 0) {
		return;
	}
	std::scoped_lock lock(nodes_mutex);
	tombstones -= std::erase_if(nodes, [](const _detail::ControlBox& control) {
		return control.node == nullptr && control.ref_count.load(std::memory_order_acquire) == 0;
	});
}

void INodeOwner::reloadScriptsUsing(UID script_uid) noexcept {
	ZoneScoped;
	// rebuilding a script replays its lifecycle so not while running
	if (!isEditing()) {
		return;
	}
	std::vector<Box<Node>> affected;
	{
		std::scoped_lock lock(nodes_mutex);
		forEachNode([&](const _detail::ControlBox& control) {
			if (control.node == nullptr) {
				return;
			}
			const bool uses_script = std::ranges::any_of(control.node->m_scripts, [&](const auto& handle) {
				return handle.uid().data() == script_uid.data();
			});
			if (uses_script) {
				affected.push_back(control.node->box());
			}
		});
	}
	// runtime rebuild runs lua that can retake nodes_mutex
	for (Box<Node>& node : affected) {
		if (node.exists()) {
			node->reloadScripts();
		}
	}
}

void INodeOwner::rebindAssetHandles(UID asset_uid) noexcept {
	ZoneScoped;
	std::vector<Box<Node>> alive;
	{
		std::scoped_lock lock(nodes_mutex);
		forEachNode([&](const _detail::ControlBox& control) {
			if (control.node != nullptr) {
				alive.push_back(control.node->box());
			}
		});
	}

	// for every asset handle field (single or array) that holds this UID, write the same value back
	// the field's setter re-resolves the handle against the asset manager and picks up the reloaded asset
	for (Box<Node>& node : alive) {
		if (!node.exists() || node->info() == nullptr) {
			continue;
		}
		node->info()->forEachBaseType([&](const NodeInfo& level) {
			for (const FieldInfo& field : level.all_fields) {
				if (field.value_type != FieldType::uid_t || !field.get || !field.set || !field.type.contains("Handle<")) {
					continue;
				}
				const std::any value = field.get(&*node);
				bool uses_asset = false;
				if (!field.is_array) {
					const auto* uid = std::any_cast<UID>(&value);
					uses_asset = uid != nullptr && uid->data() == asset_uid.data();
				} else if (const auto* uids = std::any_cast<std::vector<UID>>(&value)) {
					uses_asset = std::ranges::any_of(*uids, [&](const UID& uid) { return uid.data() == asset_uid.data(); });
				}
				if (uses_asset) {
					field.set(&*node, value);
					node->onReflectedFieldChanged(field.name);
				}
			}
		});
	}
}

void INodeOwner::describeNodes(const std::function<void(UID uid, UID prefab, std::string path)>& add) noexcept {
	const TreeReadLock tree(this);
	std::scoped_lock lock(nodes_mutex);
	forEachNode([&](const _detail::ControlBox& control) {
		const Node* node = control.node;
		if (node == nullptr) {
			return;
		}
		UID prefab = owningPrefabUid();
		std::string path(node->name());
		if (!node->m_parent.exists() && node->isInstanceRoot()) {
			prefab = node->sourcePrefab().uid();
		}
		for (const Node* above = node; above->m_parent.exists();) {
			above = &*above->m_parent;
			path = std::format("{}/{}", above->name(), path);
			if (prefab == owningPrefabUid() && above->isInstanceRoot()) {
				prefab = above->sourcePrefab().uid();
			}
		}
		add(node->uid(), prefab, std::move(path));
	});
}

void INodeOwner::refreshNodeInfos() noexcept {
	std::scoped_lock lock(nodes_mutex);
	forEachNode([](const _detail::ControlBox& control) {
		if (control.node != nullptr) {
			control.node->refreshInfo();
		}
	});
}

}

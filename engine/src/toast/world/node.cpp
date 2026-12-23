/**
 * @file node.cpp
 * @ingroup api_world
 */

#include "node.hpp"

#include "tree_lock.hpp"
#include "world.hpp"

#include <toast/scripting/lua_state.hpp>
#include <toast/scripting/script_runtime.hpp>

namespace toast::_detail {

void callNodeScripts(Node* node, std::string_view name, std::span<const std::any> args) noexcept {
	if (auto* rt = node->scriptRuntime()) {
		rt->callWithAnyArgs(name, args);
	}
}

void setNodeScriptVar(Node* node, std::string_view name, const std::any& value) noexcept {
	if (auto* rt = node->scriptRuntime()) {
		rt->setVar(name, value);
	}
}

auto getNodeScriptVar(const Node* node, std::string_view name) noexcept -> std::any {
	if (auto* rt = const_cast<Node*>(node)->scriptRuntime()) {
		return rt->getVar(name);
	}
	return {};
}

}

namespace toast {

Node::Node() = default;
Node::~Node() = default;

auto Node::uid() const noexcept -> const UID& {
	return m_uid;
}

auto Node::rid() const noexcept -> std::uintptr_t {
	return m_box.rid();
}

auto Node::name() const noexcept -> std::string_view {
	return m_name;
}

void Node::name(std::string_view name) noexcept {
	m_name = name;
}

auto Node::enabled() const noexcept -> bool {
	return m_local_enabled && m_inherited_enabled;
}

void Node::enabled(bool value) noexcept {
	ZoneScoped;

	// nothing changes, and under a disabled ancestor the flag isn't even stored (see the warning in node.hpp)
	if (m_local_enabled == value) {
		return;
	}
	if (not m_inherited_enabled) {
		return;
	}
	m_local_enabled = value;
	TOAST_TRACE("Node", "{} ({}) {}", name(), uid(), value ? "enabled" : "disabled");
	if (m_owner != nullptr) {
		m_owner->nodeEnabledChanged(*this);
	}

	// this node first, then the subtree; a snapshot because onEnable may create or destroy children
	if (value) {
		callTick(m_info, TickFunctionList::on_enable);
	} else {
		callTick(m_info, TickFunctionList::on_disable);
	}

	for (Box<Node> c : childrenSnapshot()) {
		if (c.exists()) {
			c->inheritedEnabled(value);
		}
	}
}

auto Node::box() const noexcept -> Box<Node> {
	return m_box;
}

auto Node::parent() noexcept -> Box<Node> {
	Box<Node> result;
	{
		const TreeReadLock lock(*this);
		result = m_parent;
	}
	if (result.exists()) {
		m_owner->registerDependency(*result, *this);
	}
	return result;
}

auto Node::childrenSnapshot() const -> std::vector<Box<Node>> {
	const TreeReadLock lock(*this);
	return m_children;
}

auto Node::info() const -> const NodeInfo* {
	return m_info;
}

void Node::refreshInfo() {
	const NodeInfo* current = NodeRegistry::reflect(m_reflect_type_name);
	if (current && current != m_info) {
		m_info = current;
	}
}

auto Node::sourcePrefab() const noexcept -> const assets::Handle<assets::Prefab>& {
	return m_source_prefab;
}

auto Node::isInstanceRoot() const noexcept -> bool {
	return m_source_prefab.uid().data() != 0;
}

auto Node::root() const noexcept -> Box<Node> {
	const TreeReadLock lock(*this);
	return rootUnlocked();
}

auto Node::rootUnlocked() const noexcept -> Box<Node> {
	const Node* n = this;
	while (true) {
		if (n->isInstanceRoot() || not n->m_parent.exists()) {
			return n->box();
		}
		n = &*n->m_parent;
	}
}

auto Node::find(std::string_view query) -> Box<Node> {
	if (not m_owner) {
		return {};
	}
	return m_owner->findFrom(*this, query);
}

auto Node::find(const UID& uid) -> Box<Node> {
	if (not m_owner) {
		return {};
	}
	return m_owner->findFrom(*this, uid);
}

auto Node::search(std::string_view query) -> std::vector<Box<Node>> {
	if (not m_owner) {
		return {};
	}
	return m_owner->searchFrom(*this, query);
}

auto Node::childrenOfType(const NodeInfo* type) const -> std::vector<Box<Node>> {
	std::vector<Box<Node>> out;
	if (not type) {
		return out;
	}
	const TreeReadLock lock(*this);
	for (const auto& c : m_children) {
		if (c.exists() and c->info() and c->info()->isA(type)) {
			out.push_back(c);
		}
	}
	return out;
}

auto Node::searchType(const NodeInfo* type) const -> std::vector<Box<Node>> {
	std::vector<Box<Node>> out;
	if (not type) {
		return out;
	}
	const TreeReadLock lock(*this);
	auto dfs = [&](this auto&& self, const Node& n) -> void {
		for (const auto& c : n.m_children) {
			if (not c.exists()) {
				continue;
			}
			if (c->info() and c->info()->isA(type)) {
				out.push_back(c);
			}
			self(*c);
		}
	};
	dfs(*this);
	return out;
}

void Node::addDependsOn(Node& other) {
	m_owner->registerDependency(other, *this);
}

void Node::removeDependsOn(Node& other) {
	m_owner->unregisterDependency(other, *this);
}

auto Node::listener() noexcept -> event::Listener& {
	if (not m_listener) {
		m_listener = std::make_unique<event::Listener>();
		m_listener->enabled(m_owner == nullptr || m_owner->receivesEvents());
		TOAST_TRACE("Node", "Created listener for {} ({})", name(), uid());
	}

	return *m_listener;
}

void Node::inheritedEnabled(bool value) noexcept {
	ZoneScoped;

	if (m_inherited_enabled == value) {
		return;
	}
	m_inherited_enabled = value;

	if (m_local_enabled) {
		if (value) {
			callTick(m_info, TickFunctionList::on_enable);
		} else {
			callTick(m_info, TickFunctionList::on_disable);
		}
	}

	for (Box<Node> c : childrenSnapshot()) {
		if (c.exists()) {
			c->inheritedEnabled(value);
		}
	}
}

void Node::changeNodeState(NodeState state) noexcept {
	m_state = state;
	for (Box<Node> c : childrenSnapshot()) {
		if (c.exists()) {
			c->changeNodeState(state);
		}
	}
}

auto Node::hasTickFunction(TickFunctionList mask) const noexcept -> bool {
	if (m_info && m_info->hasFunction(mask)) {
		return true;
	}
	return m_script_runtime && m_script_runtime->hasTick(mask);
}

auto Node::scriptVm(TickFunctionList func) const noexcept -> std::optional<usize> {
	if (m_script_runtime && m_script_runtime->hasTick(func)) {
		return m_script_runtime->stateIndex();
	}
	return luaAffinity();
}

auto Node::scriptVmAny() const noexcept -> std::optional<usize> {
	if (m_script_runtime && m_script_runtime->instanceCount() > 0) {
		return m_script_runtime->stateIndex();
	}
	return luaAffinity();
}

void Node::interactsWith(Node& other) {
	if (m_owner != nullptr) {
		m_owner->registerInteraction(*this, other);
	}
}

auto Node::hasCallable(std::string_view callable_name) const noexcept -> bool {
	if (m_info && m_info->getMethod(callable_name)) {
		return true;
	}
	return m_script_runtime && m_script_runtime->hasFunction(callable_name);
}

void Node::loadScripts() noexcept {
	onScriptsReloading();
	// a running runtime must not be freed under its own frames
	scripting::ScriptRuntime::retire(std::move(m_script_runtime));
	m_script_runtime.reset();
	scripting::ScriptRuntime::bumpPlacementGeneration();
	const std::optional<size_t> placed = std::exchange(m_script_vm, std::nullopt);
	if (m_scripts.empty()) {
		if (placed.has_value() && scripting::LuaState::exists()) {
			scripting::LuaState::get().unassign(m_script_group, *placed);
		}
		return;
	}
	m_script_runtime = std::make_unique<scripting::ScriptRuntime>(m_box, m_scripts, m_script_group, placed);
	scripting::ScriptRuntime::bumpPlacementGeneration();
}

void Node::reloadScripts() noexcept {
	ZoneScopedN("Lua reload");    // NOLINT
	using scripting::LuaVarDesc;

	/// One exported script variable captured before the rebuild
	struct SavedVar {
		std::string path;              ///< Variable path inside its script instance
		scripting::LuaVarKind kind;    ///< Kind it had; a changed kind means the value is dropped
		bool is_array;                 ///< Whether it was an array; must match too
		std::any value;                ///< The captured value
	};

	/// One editor-made connection from a Lua signal, captured before the rebuild
	struct SavedLuaSignal {
		std::string signal;                             ///< Signal name declared by the script
		UID target;                                     ///< Target node, looked up again with find(const UID&)
		std::string function;                           ///< Function called on the target
		bool forwards_args = true;                      ///< Whether the signal's arguments are passed on
		std::vector<signals::ParamBinding> bindings;    ///< Fixed argument bindings set in the editor
	};

	std::vector<std::vector<SavedVar>> saved;
	std::vector<SavedLuaSignal> editor_signals;
	// remember how far the node got, the replay below brings the new instances to the same point
	const u8 reached = m_lifecycle;

	// phase 1
	// wind the old instances down in reverse lifecycle order, and keep the signal connections the editor
	// made (script-made ones are rebuilt by the scripts themselves when they run init again)
	if (m_script_runtime) {
		if ((reached & lifecycle_enabled) != 0 && enabled()) {
			m_script_runtime->call(TickFunctionList::on_disable);
		}
		if ((reached & lifecycle_begun) != 0) {
			m_script_runtime->call(TickFunctionList::end);
		}
		if ((reached & lifecycle_initialized) != 0) {
			m_script_runtime->call(TickFunctionList::destroy);
		}

		for (const std::string& signal_name : m_script_runtime->luaSignals()) {
			for (const signals::ConnectionInfo& connection : m_script_runtime->luaSignalConnections(signal_name)) {
				if (connection.source == signals::ConnectionSource::editor) {
					editor_signals.push_back(
					    {.signal = signal_name,
							 .target = connection.target,
							 .function = connection.function,
							 .forwards_args = connection.forwards_args,
							 .bindings = connection.bindings}
					);
				}
			}
		}
	}

	// phase 2
	// Snapshot every exported variable per script instance, keyed by path with its kind and arrayness
	if (m_script_runtime) {
		saved.resize(m_script_runtime->instanceCount());
		for (usize i = 0; i < m_script_runtime->instanceCount(); ++i) {
			const scripting::ScriptSchema* schema = m_script_runtime->instanceSchema(i);
			if (schema == nullptr) {
				continue;
			}
			schema->forEach([&](const LuaVarDesc& d) {
				std::any value = m_script_runtime->getVarByPath(i, d.path);
				if (value.has_value()) {
					saved[i].push_back({d.path, d.kind, d.is_array, std::move(value)});
				}
			});
		}
	}

	// phase 3
	// Rebuild, then copy values back by instance index
	// A variable only survives if the new script still declares it with the same kind and arrayness,
	// so a type change in the script resets it to the new default
	loadScripts();

	usize preserved = 0;
	if (m_script_runtime) {
		const usize shared = std::min(saved.size(), m_script_runtime->instanceCount());
		for (usize i = 0; i < shared; ++i) {
			const scripting::ScriptSchema* schema = m_script_runtime->instanceSchema(i);
			if (schema == nullptr) {
				continue;
			}
			for (const SavedVar& var : saved[i]) {
				const LuaVarDesc* desc = schema->find(var.path);
				if (desc != nullptr && desc->kind == var.kind && desc->is_array == var.is_array &&
				    m_script_runtime->setVarByPath(i, var.path, var.value)) {
					++preserved;
				}
			}
		}
	}

	// phase 4
	// reconnect editor signals; targets are found by UID, so a target that's gone is dropped silently
	if (m_script_runtime && m_owner != nullptr) {
		for (const SavedLuaSignal& saved_signal : editor_signals) {
			if (Box<Node> target = find(saved_signal.target); target.exists()) {
				m_script_runtime->connectLuaSignal(
				    saved_signal.signal, *target, saved_signal.function, saved_signal.forwards_args, saved_signal.bindings
				);
			}
		}
	}

	// phase 5
	// replay the lifecycle on the scripts only (the C++ side never left), in forward order
	if (m_script_runtime) {
		if ((reached & lifecycle_loaded) != 0) {
			m_script_runtime->call(TickFunctionList::load);
		}
		if ((reached & lifecycle_initialized) != 0) {
			m_script_runtime->call(TickFunctionList::init);
		}
		if ((reached & lifecycle_begun) != 0) {
			m_script_runtime->call(TickFunctionList::begin);
		}
		if ((reached & lifecycle_enabled) != 0 && enabled()) {
			m_script_runtime->call(TickFunctionList::on_enable);
		}
	}

	TOAST_INFO("Lua", "Reloaded scripts on {} ({}): {} value(s) preserved", name(), uid(), preserved);
	onScriptsReloaded();
}

void Node::callTick(const NodeInfo* info, TickFunctionList func_type) noexcept {
	if (!info) {
		TOAST_WARN("Node", "Tried to call a tick function but reflection data is null");
		return;
	}

#if defined(TOAST_PROFILE_NODE_TICKS)
	constexpr bool k_profile_frame_ticks = true;
#else
	constexpr bool k_profile_frame_ticks = false;
#endif
	// per-frame ticks only get a Tracy zone when TOAST_PROFILE_NODE_TICKS is defined
	// thousands of zones per frame would swamp the profiler
	// Lifecycle calls are rare and always get one
	const bool frame_tick = hasFlag(TickFunctionList::tick_mask, func_type);
	ZoneNamed(tick_zone, k_profile_frame_ticks || !frame_tick);    // NOLINT
	if (k_profile_frame_ticks || !frame_tick) {
		ZoneNameVF(tick_zone, "%s [%s] callTick(%s)", name().data(), info->type.data(), tickFunctionName(func_type).data());
	}

	callTickNative(info, func_type);

	if (info == m_info) {
		callTickScripts(func_type);
	}
}

void Node::callTickScripts(TickFunctionList func_type) noexcept {
	if (hasFlag(TickFunctionList::tick_mask, func_type) && not enabled()) {
		return;
	}
	if (m_script_runtime) {
		m_script_runtime->call(func_type);
	}
}

void Node::callTickNative(const NodeInfo* info, TickFunctionList func_type) noexcept {
	if (!info) {
		TOAST_WARN("Node", "Tried to call a tick function but reflection data is null");
		return;
	}

	if (hasFlag(TickFunctionList::tick_mask, func_type) && not enabled()) {
		return;
	}

	// walk base to derived
	if (info->base_type) {
		callTickNative(info->base_type, func_type);
	}

	// bookkeeping for reloadScripts(), done once at the most derived level
	if (info == m_info) {
		switch (func_type) {
			case TickFunctionList::load: m_lifecycle |= lifecycle_loaded; break;
			case TickFunctionList::init: m_lifecycle |= lifecycle_initialized; break;
			case TickFunctionList::begin: m_lifecycle |= lifecycle_begun; break;
			case TickFunctionList::on_enable: m_lifecycle |= lifecycle_enabled; break;
			case TickFunctionList::on_disable: m_lifecycle &= static_cast<u8>(~lifecycle_enabled); break;
			case TickFunctionList::end: m_lifecycle &= static_cast<u8>(~(lifecycle_begun | lifecycle_enabled)); break;
			case TickFunctionList::destroy: m_lifecycle = 0; break;
			default: break;
		}
	}

	if (info == m_info && func_type == TickFunctionList::init && !m_script_runtime && !m_scripts.empty()) {
		TOAST_WARN("Lua", "{} ({}) has scripts but no script runtime, so they will not run", name(), uid());
	}

	// pick this level's generated invoker for the stage
	// The list only has entries for functions this exact class declares, so a level without one is skipped and
	// the base's version isn't run twice
	const TickFunctions& funcs = info->functions;
	TickFunctions::Invoker invoker = nullptr;

	if (hasFlag(func_type, TickFunctionList::load) && hasFlag(funcs.list, TickFunctionList::load)) {
		invoker = funcs.load;
	} else if (hasFlag(func_type, TickFunctionList::save) && hasFlag(funcs.list, TickFunctionList::save)) {
		invoker = funcs.save;
	} else if (hasFlag(func_type, TickFunctionList::editor_tick) && hasFlag(funcs.list, TickFunctionList::editor_tick)) {
		invoker = funcs.editor_tick;
	} else if (hasFlag(func_type, TickFunctionList::init) && hasFlag(funcs.list, TickFunctionList::init)) {
		invoker = funcs.init;
	} else if (hasFlag(func_type, TickFunctionList::destroy) && hasFlag(funcs.list, TickFunctionList::destroy)) {
		invoker = funcs.destroy;
	} else if (hasFlag(func_type, TickFunctionList::begin) && hasFlag(funcs.list, TickFunctionList::begin)) {
		invoker = funcs.begin;
	} else if (hasFlag(func_type, TickFunctionList::end) && hasFlag(funcs.list, TickFunctionList::end)) {
		invoker = funcs.end;
	} else if (hasFlag(func_type, TickFunctionList::on_enable) && hasFlag(funcs.list, TickFunctionList::on_enable)) {
		invoker = funcs.on_enable;
	} else if (hasFlag(func_type, TickFunctionList::on_disable) && hasFlag(funcs.list, TickFunctionList::on_disable)) {
		invoker = funcs.on_disable;
	} else if (hasFlag(func_type, TickFunctionList::early_tick) && hasFlag(funcs.list, TickFunctionList::early_tick)) {
		invoker = funcs.early_tick;
	} else if (hasFlag(func_type, TickFunctionList::tick) && hasFlag(funcs.list, TickFunctionList::tick)) {
		invoker = funcs.tick;
	} else if (hasFlag(func_type, TickFunctionList::fixed_tick) && hasFlag(funcs.list, TickFunctionList::fixed_tick)) {
		invoker = funcs.fixed_tick;
	} else if (hasFlag(func_type, TickFunctionList::late_fixed_tick) && hasFlag(funcs.list, TickFunctionList::late_fixed_tick)) {
		invoker = funcs.late_fixed_tick;
	} else if (hasFlag(func_type, TickFunctionList::late_tick) && hasFlag(funcs.list, TickFunctionList::late_tick)) {
		invoker = funcs.late_tick;
	}

	if (invoker) {
		invoker(this);
	}

	// the lifecycle signals fire once per call, after every level's function has run
	// The recursion visits the most derived level last, so that's where they go
	// The base levels skip it
	if (info != m_info) {
		return;
	}
	switch (func_type) {
		case TickFunctionList::on_enable: on_enable.fire(this->box()); break;
		case TickFunctionList::on_disable: on_disable.fire(this->box()); break;
		case TickFunctionList::begin: on_begin.fire(this->box()); break;
		case TickFunctionList::end: on_end.fire(this->box()); break;
		default: break;
	}
}

void Node::propagateCallTick(const NodeInfo* info, TickFunctionList func_type) noexcept {
	ZoneScoped;
	ZoneNameF("propagateCallTick(%s) %s", tickFunctionName(func_type).data(), name().data());
	// snapshot before running
	// children created by this node's own init/begin run their stages themselves
	std::vector<Box<Node>> children = childrenSnapshot();

	callTick(info, func_type);

	for (Box<Node>& child : children) {
		if (child.exists()) {
			child->propagateCallTick(child->info(), func_type);
		}
	}
}

void Node::propagateEnable() noexcept {
	if (!enabled()) {
		return;
	}

	// inherited flags already set so inheritedEnabled skips children
	// snapshot since a child spawned in onEnable propagates itself
	std::vector<Box<Node>> children = childrenSnapshot();
	callTick(info(), TickFunctionList::on_enable);
	for (auto& child : children) {
		if (child.exists()) {
			child->m_inherited_enabled = true;
			child->propagateEnable();
		}
	}
}

}

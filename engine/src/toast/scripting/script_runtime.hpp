/**
 * @file script_runtime.hpp
 * @author Xein
 * @date 10 Jul 2026
 * @brief ScriptInstance (one script on one node) and ScriptRuntime (all of a node's scripts)
 * @ingroup api_scripting
 *
 * A script is a Lua chunk that returns a table. The engine runs the chunk once per node it's attached to,
 * keeps the returned table as that node's `self`, reads its exported vars and functions, and calls the
 * lifecycle functions it defines.
 * @code{.lua}
 * local M = {}
 *
 * ---@range 0 20
 * ---@unit "m/s"
 * M.speed = 4.0               -- exported var, shows up in the inspector
 * M.target_name = "Goal"
 * M._timer = 0                -- leading underscore: private, not exported
 * M.reached = Signal.create("number")
 *
 * function M:init()
 *     self._timer = 0
 *     self._target = self:root():find(self.target_name)   -- nil if there's no such node
 * end
 *
 * function M:tick()
 *     self._timer = self._timer + Time.delta()
 *     local target = self._target
 *     if target and target:exists() then
 *         local to = target.position - self.position
 *         if to:length() < 0.1 then
 *             self.reached:fire(self._timer)
 *         else
 *             self.position = self.position + to:normalize() * self.speed * Time.delta()
 *         end
 *     end
 * end
 *
 * function M:_end() end       -- "end" is a Lua keyword, so the phase is `_end`
 *
 * return M
 * @endcode
 * @see @ref scripting_overview
 */

#pragma once

#include <any>
#include <atomic>
#include <cstdint>
#include <lua.hpp>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <toast/assets/script.hpp>
#include <toast/export.hpp>
#include <toast/reflect/reflect_node.hpp>
#include <toast/scripting/lua_signal.hpp>
#include <toast/scripting/luabridge.hpp>
#include <toast/scripting/node_proxy.hpp>
#include <toast/scripting/script_context.hpp>
#include <toast/scripting/script_schema.hpp>
#include <toast/types.hpp>
#include <toast/world/box.hpp>
#include <unordered_map>
#include <vector>

namespace toast {
class Node;
}

namespace scripting {

/**
 * @brief Links a script's `self` table to its node, shared by the table's metamethods
 *
 * Lua holds it through a `toast.ScriptBinding` userdata in the metamethod upvalues. When the instance
 * dies, `alive` goes false so any `self` a script kept (in a closure, another node's table) raises
 * "this script instance was unloaded" instead of touching a dead node.
 */
struct ScriptBinding {
	/// @param node_proxy The node the script is attached to
	explicit ScriptBinding(NodeProxy node_proxy) : proxy(std::move(node_proxy)) { }

	NodeProxy proxy;                   ///< The node behind `self`
	std::atomic<bool> alive {true};    ///< Cleared by ~ScriptInstance
};

/**
 * @brief One script attached to one node: its `self` table, schema, signals and tick mask
 *
 * Built and destroyed with the interpreter locked. Every call goes through pcall with a traceback, so a
 * Lua error is logged (`Error in tick(): <file>:<line>: ...`) and the frame carries on.
 *
 * The constructor replaces the returned table's metatable, so a script can't use `setmetatable(M, Base)`
 * for inheritance; copy base functions into `M` instead.
 * @warning Not thread-safe; callers hold the interpreter's lock (ScriptRuntime does that).
 */
class ScriptInstance {
public:
	/**
	 * @brief Runs the script chunk and wraps the table it returns
	 *
	 * On a load error, runtime error, or a chunk that doesn't return a table, logs and leaves the instance invalid (every
	 * call becomes a no-op).
	 * @param vm_index Interpreter index
	 * @param l        That interpreter, locked by the caller
	 * @param script   Script asset
	 * @param proxy    Node the script is attached to
	 * @param token    Liveness token of the owning runtime
	 */
	ScriptInstance(
	    usize vm_index, lua_State* l, const assets::Handle<assets::Script>& script, NodeProxy proxy,
	    std::shared_ptr<RuntimeToken> token
	);

	/// Marks the binding dead; releasing `self` requires the interpreter lock
	~ScriptInstance();

	ScriptInstance(ScriptInstance&&) = delete;                            ///< Not movable
	auto operator=(ScriptInstance&&) -> ScriptInstance& = delete;         ///< Not movable
	ScriptInstance(const ScriptInstance&) = delete;                       ///< Not copyable
	auto operator=(const ScriptInstance&) -> ScriptInstance& = delete;    ///< Not copyable

	/**
	 * @brief Calls `self:<fn_name>()` if the table has that function (raw lookup, no metatable)
	 * @param fn_name Function
	 */
	void call(std::string_view fn_name) noexcept;

	/**
	 * @brief Calls `self:<name>(...)` with arguments copied from a stack slot range of the same interpreter
	 * @param name      Function
	 * @param l         Interpreter holding the arguments
	 * @param args_base First argument slot
	 * @param n_args    Argument count, return values are discarded
	 */
	void callWithLuaStack(std::string_view name, lua_State* l, int args_base, int n_args) noexcept;

	/**
	 * @brief Calls `self:<name>(event)` for a `listener:subscribe` by method name
	 * @param name        Method
	 * @param l           Interpreter
	 * @param event_index Slot of the event table
	 * @return true if the method returned exactly `true` (event consumed)
	 */
	auto callEventMethod(std::string_view name, lua_State* l, int event_index) noexcept -> bool;

	/**
	 * @brief Calls `self:<name>(...)` converting each std::any with anyValueToLuaRef()
	 * @param name Function
	 * @param args Arguments
	 */
	void callWithAnyArgs(std::string_view name, std::span<const std::any> args) noexcept;

	/**
	 * @brief Overwrites a top-level key, only if it already exists in the table
	 * @param name  Key
	 * @param value New value
	 * @return false if the key is absent (nil), so another instance can take it
	 */
	auto setVar(std::string_view name, const std::any& value) noexcept -> bool;

	/**
	 * @param name Top-level key
	 * @return Its value via luaRefValueToAny(), empty for nil or unsupported values
	 */
	[[nodiscard]]
	auto getVar(std::string_view name) const noexcept -> std::any;

	/**
	 * @param path `group/sub/name` path
	 * @return The value, or empty if a segment is missing
	 */
	[[nodiscard]]
	auto getVarByPath(std::string_view path) const noexcept -> std::any;

	/**
	 * @brief Overwrites the existing value at a `group/sub/name` path
	 * @param path  Path
	 * @param value New value
	 * @return false if the path doesn't lead to an existing value
	 */
	auto setVarByPath(std::string_view path, const std::any& value) noexcept -> bool;

	/**
	 * @param fn_name Name
	 * @return true if the table holds a function under that key right now
	 */
	[[nodiscard]]
	auto hasFunction(std::string_view fn_name) const noexcept -> bool;

	/**
	 * @brief Lock-free check against the functions seen at load time (functions added later aren't known)
	 * @param fn_name Name
	 * @return true if the table had that function when the script loaded
	 */
	[[nodiscard]]
	auto knowsFunction(std::string_view fn_name) const noexcept -> bool {
		return m_function_names.contains(fn_name);
	}

	/// @return The script's `Signal.create` fields by key
	[[nodiscard]]
	auto luaSignals() const noexcept -> const std::unordered_map<std::string, LuaSignal>& {
		return m_lua_signals;
	}

	/// @return The script's `Signal.create` fields by key
	[[nodiscard]]
	auto luaSignals() noexcept -> std::unordered_map<std::string, LuaSignal>& {
		return m_lua_signals;
	}

	/// @return Vars, groups and functions read at load time
	[[nodiscard]]
	auto schema() const noexcept -> const ScriptSchema& {
		return m_schema;
	}

	/// @return false if the script failed to load; such an instance does nothing
	[[nodiscard]]
	auto isValid() const noexcept -> bool {
		return m_valid;
	}

	/// @return The lifecycle phases this script defines a function for
	[[nodiscard]]
	auto tickMask() const noexcept -> toast::TickFunctionList {
		return m_tick_mask;
	}

	/// @return The script asset's path; used in log messages
	[[nodiscard]]
	auto name() const noexcept -> const std::string& {
		return m_name;
	}

private:
	lua_State* m_state = nullptr;                                           ///< Interpreter the table lives on
	usize m_vm_index = 0;                                                   ///< Its pool index
	std::shared_ptr<ScriptBinding> m_binding;                               ///< Shared with the metamethods
	std::shared_ptr<RuntimeToken> m_token;                                  ///< Owning runtime's token
	std::unique_ptr<luabridge::LuaRef> m_self;                              ///< The script's table
	bool m_valid = false;                                                   ///< Loaded and returned a table
	std::string m_name;                                                     ///< Script path
	ScriptSchema m_schema;                                                  ///< Exported vars and functions
	std::unordered_map<std::string, LuaSignal> m_lua_signals;               ///< `Signal.create` fields
	std::set<std::string, std::less<>> m_function_names;                    ///< Every function key at load, `_` ones included
	toast::TickFunctionList m_tick_mask = toast::TickFunctionList::none;    ///< See tickMask()

	/// Sets `__index`/`__newindex` on `self` so missing keys fall through to the node
	void installMetatable() noexcept;
	/// Builds m_schema, m_lua_signals and m_function_names from the table and the source text
	/// @param src Script source, used for declaration order and `---@` annotations
	void extractSchema(std::string_view src) noexcept;
	/// Sets m_tick_mask from the lifecycle function names present at load
	void snapshotTickMask() noexcept;

	/**
	 * @brief Pushes the value at a `/` path onto the stack
	 * @param path Path
	 * @return false (nothing pushed) if a middle segment isn't a table
	 */
	[[nodiscard]]
	auto pushByPath(std::string_view path) const noexcept -> bool;
};

/**
 * @brief The node behind a script's `self` table
 * @param table Any Lua value
 * @return The node, or an empty proxy if the value isn't a live script table
 */
[[nodiscard]]
auto nodeOfSelfTable(const luabridge::LuaRef& table) -> NodeProxy;

/**
 * @brief Reads a Lua value as a node: a node handle, or a script's `self`
 *
 * Every place that takes a node from Lua goes through this, so `self` works
 * anywhere a handle does: signal arguments, Box fields, method arguments,
 * node lists, `addDependsOn`.
 *
 * @param value Any Lua value
 * @return The proxy, or nullopt for anything else (nil included); it may point at a destroyed node, so check exists()
 */
[[nodiscard]]
auto toNodeProxy(const luabridge::LuaRef& value) -> std::optional<NodeProxy>;

/**
 * @brief All scripts attached to one node, sharing one interpreter, owned by Node
 *
 * Every public call locks the interpreter. When it can't (the caller's thread owns another busy
 * interpreter), calls that have no result to return are queued on ScriptDispatch and run at the end of
 * the current wave; reads return empty and log a warning.
 * @threadsafe Public members may be called from any thread.
 * @see @ref scripting_overview
 */
class ScriptRuntime {
public:
	/**
	 * @brief Picks an interpreter and loads every script on it, in order
	 * @param node Owning node
	 * @param scripts Script assets; unloaded handles are skipped
	 * @param group Placement group (LuaState::newGroup()), 0 for none
	 * @param placed Interpreter to use instead of assigning one (already counted by the caller)
	 */
	ScriptRuntime(
	    toast::Box<toast::Node> node, const std::vector<assets::Handle<assets::Script>>& scripts, u64 group = 0,
	    std::optional<usize> placed = std::nullopt
	);
	/// Kills the token, drops event subscriptions, releases the placement and retires the instances
	~ScriptRuntime();

	ScriptRuntime(const ScriptRuntime&) = delete;                       ///< Not copyable
	auto operator=(const ScriptRuntime&) -> ScriptRuntime& = delete;    ///< Not copyable

	/**
	 * @brief Runs one lifecycle phase on every script that defines it, in attach order
	 *
	 * Waits for the interpreter if allowed; if not, queues the phase.
	 * @param phase A single phase flag; see the file comment for names
	 */
	void call(toast::TickFunctionList phase) noexcept;

	/**
	 * @brief Calls `self:<fn_name>()` on every script that has it, or queues it
	 * @param fn_name Function
	 */
	void call(std::string_view fn_name) noexcept;

	/**
	 * @param fn_name Name
	 * @return true if any script has that function (known at load, or present now)
	 */
	[[nodiscard]]
	auto hasFunction(std::string_view fn_name) const noexcept -> bool;

	/// @return Exported functions of all scripts, merged by name (for signal target pickers)
	[[nodiscard]]
	auto functions() const noexcept -> std::vector<LuaFunctionDesc>;

	/**
	 * @brief Calls a script function with arguments taken from another Lua stack
	 *
	 * Same interpreter: the values are passed as they are (tables, functions, `self` all work). Different interpreter:
	 * each argument is converted to std::any first, so only plain values survive, and the call goes through
	 * callWithAnyArgs() (possibly queued).
	 * @param name      Function
	 * @param l         Caller's interpreter
	 * @param args_base First argument slot
	 * @param n_args    Count
	 */
	void callWithLuaStack(std::string_view name, lua_State* l, int args_base, int n_args) noexcept;

	/**
	 * @brief Event delivery for method subscriptions
	 * @param name        Method
	 * @param l           Interpreter
	 * @param event_index Event slot
	 * @return true once a script consumes the event; later scripts aren't called
	 */
	auto callEventMethod(std::string_view name, lua_State* l, int event_index) noexcept -> bool;

	/**
	 * @brief Calls a script function on every script with converted arguments, or queues it
	 * @param name Function
	 * @param args Arguments
	 */
	void callWithAnyArgs(std::string_view name, std::span<const std::any> args) noexcept;

	/**
	 * @brief Sets a top-level var on the first script that has it, or queues the write
	 * @param name  Var
	 * @param value Value
	 */
	void setVar(std::string_view name, const std::any& value) noexcept;

	/**
	 * @param name Var
	 * @return The first non-empty value across scripts; empty if busy (with a warning)
	 */
	[[nodiscard]]
	auto getVar(std::string_view name) const noexcept -> std::any;

	/// @return Names of every script signal, deduplicated
	[[nodiscard]]
	auto luaSignals() const -> std::vector<std::string>;

	/**
	 * @param name Signal
	 * @return Its connections, empty if unknown
	 */
	[[nodiscard]]
	auto luaSignalConnections(std::string_view name) const -> std::vector<signals::ConnectionInfo>;

	/**
	 * @param name Signal
	 * @return The type names given to `Signal.create`
	 */
	[[nodiscard]]
	auto luaSignalArgTypes(std::string_view name) const -> std::vector<std::string>;
	/**
	 * @brief Connects a script signal to a node function as an editor connection (saved with the prefab)
	 * @param name          Signal
	 * @param target        Receiving node
	 * @param function      Function on the target
	 * @param forwards_args Pass the signal's arguments
	 * @param bindings      Per-parameter overrides
	 * @return false if no script has that signal or the connection failed
	 */
	auto connectLuaSignal(
	    std::string_view name, toast::Node& target, std::string_view function, bool forwards_args,
	    const std::vector<signals::ParamBinding>& bindings = {}
	) -> bool;

	/**
	 * @brief Removes an editor connection
	 * @param name     Signal
	 * @param target   Node
	 * @param function Function
	 * @return false if not found
	 */
	auto disconnectLuaSignal(std::string_view name, toast::Node& target, std::string_view function) -> bool;

	/**
	 * @brief Removes every editor connection of a script signal
	 * @param name Signal
	 */
	void clearLuaSignal(std::string_view name);

	/// @return Number of attached scripts, failed ones included
	[[nodiscard]]
	auto instanceCount() const noexcept -> usize {
		return m_instances.size();
	}

	/**
	 * @param index Script index
	 * @return Its schema, nullptr if out of range or failed to load
	 */
	[[nodiscard]]
	auto instanceSchema(usize index) const noexcept -> const ScriptSchema*;

	/**
	 * @param index Script index
	 * @return Its asset path, empty if out of range
	 */
	[[nodiscard]]
	auto instanceScript(usize index) const noexcept -> std::string_view;

	/**
	 * @brief Reads a var of one script by path; locks
	 * @param index Script
	 * @param path  `group/name` path
	 * @return The value, or empty (with a warning if busy)
	 */
	[[nodiscard]]
	auto getVarByPath(usize index, std::string_view path) const noexcept -> std::any;

	/**
	 * @brief Writes a var of one script by path; locks
	 * @param index Script
	 * @param path  Path
	 * @param value Value
	 * @return false if busy, out of range, or the path doesn't exist
	 */
	auto setVarByPath(usize index, std::string_view path, const std::any& value) noexcept -> bool;

	/// @return An id unique to this runtime; a reload makes a new runtime with a new id, so queued work can tell
	[[nodiscard]]
	auto schemaVersion() const noexcept -> u32 {
		return m_schema_version;
	}

	/**
	 * @param mask Phases to check; defaults to the per-frame tick phases
	 * @return true if any script defines one
	 */
	[[nodiscard]]
	auto hasTick(toast::TickFunctionList mask = toast::TickFunctionList::tick_mask) const noexcept -> bool {
		return (m_tick_mask & mask) != toast::TickFunctionList::none;
	}

	/// @return The interpreter this runtime lives on
	[[nodiscard]]
	auto stateIndex() const noexcept -> usize {
		return m_state_index;
	}

	/// @return The liveness token; captured by callbacks so they can tell the runtime is gone
	[[nodiscard]]
	auto token() const noexcept -> const std::shared_ptr<RuntimeToken>& {
		return m_token;
	}

	/// @return true while any call into this runtime is on some thread's stack
	[[nodiscard]]
	auto executing() const noexcept -> bool {
		return m_active_calls.load(std::memory_order_acquire) != 0;
	}

	/**
	 * @brief Destroys a runtime, or parks it if it's still executing (a script that reloads its own node)
	 * @param runtime Runtime to drop; its token is killed right away either way
	 */
	static void retire(std::unique_ptr<ScriptRuntime> runtime) noexcept;

	/**
	 * @brief Destroys parked runtimes that have finished executing, the engine calls it once per frame
	 * @mainthread
	 */
	static void drainRetired() noexcept;

	/// @return A counter that changes whenever script placement may have changed; tick plans cache on it
	[[nodiscard]]
	static auto placementGeneration() noexcept -> uint64_t;
	/// Invalidates cached tick plans (toast::lua::invalidatePlacement() calls this)
	static void bumpPlacementGeneration() noexcept;

private:
	std::vector<std::unique_ptr<ScriptInstance>> m_instances;               ///< One per script, in attach order
	usize m_state_index = 0;                                                ///< Interpreter index
	u64 m_group = 0;                                                        ///< Placement group
	bool m_placed = false;                                                  ///< Counted in LuaState placement; undo on destroy
	lua_State* m_lua = nullptr;                                             ///< Interpreter, nullptr if loading failed
	toast::Box<toast::Node> m_node;                                         ///< Owning node
	std::shared_ptr<RuntimeToken> m_token;                                  ///< Liveness token
	toast::TickFunctionList m_tick_mask = toast::TickFunctionList::none;    ///< Union of the instances' masks
	u32 m_schema_version = 0;                                               ///< See schemaVersion()
	mutable std::atomic<int> m_active_calls {0};                            ///< See executing()

	/**
	 * @brief Queues work on ScriptDispatch for this runtime's interpreter
	 *
	 * The job looks the runtime up again through the node and drops itself if the node died or the
	 * runtime was replaced (different schemaVersion()).
	 * @tparam F `void(ScriptRuntime&)` callable
	 * @param work The work
	 */
	template<typename F>
	void deferToDispatch(F&& work) const;
};

}

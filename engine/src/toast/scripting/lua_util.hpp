/**
 * @file lua_util.hpp
 * @author Xein
 * @date 13 Jul 2026
 * @brief Protected calls with a traceback, and the per-thread nesting limit for script calls
 * @ingroup api_scripting
 */

#pragma once

struct lua_State;

namespace scripting {

/**
 * @brief `lua_pcall` with a message handler that appends `luaL_traceback` to the error
 *
 * Every engine call into Lua goes through this, which is why errors in the log carry a "stack traceback:"
 * block. On failure the error string (message plus traceback) is left on top of the stack for the caller to
 * log and pop.
 * @param state Interpreter; the function and its `nargs` arguments must be on top
 * @param nargs Number of arguments above the function
 * @param nresults Results to keep, or `LUA_MULTRET`
 * @return The `lua_pcall` status, `LUA_OK` on success
 */
auto pcallTraceback(lua_State* state, int nargs, int nresults) noexcept -> int;

/**
 * @brief Counts nested script calls on this thread and refuses one past `scripting.calls.max_depth` (48)
 *
 * A script that calls another node's function, which fires a signal back into the first one, can loop
 * forever. With the guard the innermost call is skipped and logged, and the stack unwinds normally.
 */
class ScriptDepthGuard {
public:
	/// Enters one level if there's room, otherwise marks the guard as refused
	ScriptDepthGuard() noexcept;
	/// Leaves the level entered by the constructor, if any
	~ScriptDepthGuard();

	ScriptDepthGuard(const ScriptDepthGuard&) = delete;                       ///< Not copyable
	auto operator=(const ScriptDepthGuard&) -> ScriptDepthGuard& = delete;    ///< Not copyable
	ScriptDepthGuard(ScriptDepthGuard&&) = delete;                            ///< Not movable
	auto operator=(ScriptDepthGuard&&) -> ScriptDepthGuard& = delete;         ///< Not movable

	/// @return false when the limit was hit; the caller must skip the call
	[[nodiscard]]
	auto allowed() const noexcept -> bool {
		return m_allowed;
	}

private:
	bool m_allowed;    ///< Whether this guard took a level
};

}

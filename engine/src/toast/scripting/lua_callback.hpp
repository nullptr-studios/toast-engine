/**
 * @file lua_callback.hpp
 * @author Xein
 * @date 5 Oct 2026
 * @brief A Lua function captured so C++ can call it later, from any thread, safely
 * @ingroup api_scripting
 */

#pragma once

#include <cstdint>
#include <functional>
#include <lua.hpp>
#include <memory>
#include <optional>
#include <string>
#include <toast/export.hpp>
#include <toast/scripting/luabridge.hpp>

namespace scripting {

/**
 * @brief Copyable handle to a Lua function plus the interpreter and node it came from
 *
 * This is what sits behind `defer(fn)`, `listener:subscribe(Events.X, function(e) ... end)` and
 * toast::lua::Function. It remembers the interpreter index, the node whose script was running when it was
 * captured, and that node's RuntimeToken. Calling it locks the interpreter, restores that node as the current
 * script context and runs the function under pcallTraceback(). Once the script reloads or the node goes away
 * the token dies and every call becomes a no-op that returns false.
 *
 * Copies share one registry reference. The last copy can die on any thread; the reference is then released
 * through LuaState::retireOrLeak() on the owning interpreter.
 * @threadsafe All calls may come from any thread.
 */
class LuaCallback {
public:
	/// Empty callback; operator bool is false and every call returns false/nullopt
	LuaCallback() = default;

	/**
	 * @brief Captures a Lua function value
	 *
	 * If the function was created inside a coroutine, its reference is moved to the interpreter's main thread
	 * so it outlives the coroutine.
	 * @param fn The function, the calling thread must own its interpreter
	 * @param name Label for log messages, e.g. `"deferred function"`
	 * @return The callback, or an empty one if `fn` isn't a function or doesn't belong to a pooled interpreter
	 * (that case also logs a warning)
	 */
	[[nodiscard]]
	static auto capture(const luabridge::LuaRef& fn, std::string name = {}) -> LuaCallback;

	/// true if this holds a captured function (alive or not)
	[[nodiscard]]
	explicit operator bool() const noexcept {
		return m_shared != nullptr;
	}

	/// @return Pool index of the interpreter the function lives on, or nullopt when empty
	[[nodiscard]]
	auto interpreter() const noexcept -> std::optional<usize>;

	/// @return false once the owning script runtime was torn down or reloaded, or when empty
	[[nodiscard]]
	auto alive() const noexcept -> bool;

	/**
	 * @brief Calls the function with no arguments, ignoring its result
	 *
	 * If this thread holds a different interpreter and the target is busy, the call is queued on ScriptDispatch
	 * and runs after the wave; that still counts as success.
	 * @return true if it ran (or was queued) without error
	 */
	[[nodiscard]]
	auto invoke() const noexcept -> bool;

	/**
	 * @brief Calls the function and reads a boolean result, never queues
	 * @return The boolean, nullopt if the call failed, was skipped because the interpreter was busy, or didn't
	 * return a boolean (that last case logs "expected a boolean result")
	 */
	[[nodiscard]]
	auto invokeBool() const noexcept -> std::optional<bool>;

	/**
	 * @brief Calls the function with one argument and reads a boolean result, never queues
	 *
	 * Used for event callbacks, where the return value says whether the event was consumed.
	 * @param push_argument Pushes exactly one value onto the interpreter's stack
	 * @return true/false from the function (anything but `true` is false), nullopt if the call didn't run
	 */
	[[nodiscard]]
	auto invokeWithArgument(const std::function<void(lua_State*)>& push_argument) const noexcept -> std::optional<bool>;

private:
	struct Shared;
	/// Wraps an existing shared state; used by the queued path to re-invoke itself
	/// @param shared State to share
	explicit LuaCallback(std::shared_ptr<Shared> shared) noexcept;

	/**
	 * @brief The common call path behind invoke(), invokeBool() and invokeWithArgument()
	 * @param push_argument Optional single-argument pusher
	 * @param want_result Read one boolean result into `result`
	 * @param result Out: the boolean, when `want_result` is set
	 * @param allow_queue Allow falling back to ScriptDispatch; only honored with no argument and no result
	 * @return true if the function ran or was queued
	 */
	auto execute(
	    const std::function<void(lua_State*)>* push_argument, bool want_result, std::optional<bool>& result, bool allow_queue
	) const noexcept -> bool;

	std::shared_ptr<Shared> m_shared;    ///< Captured state shared by every copy
};

}

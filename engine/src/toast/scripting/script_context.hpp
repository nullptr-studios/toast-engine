/**
 * @file script_context.hpp
 * @author Xein
 * @date 28 Sep 2026
 * @brief Which node's script is running on this thread right now, and the token that says whether it's still alive
 * @ingroup api_scripting
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <toast/types.hpp>
#include <toast/world/box.hpp>

namespace toast {
class Node;
}

namespace scripting {

/**
 * @brief Shared liveness flag for one ScriptRuntime
 *
 * Anything that holds on to Lua state past the current call (event subscriptions, captured callbacks,
 * deferred functions) keeps a copy of the token and checks `alive` before touching the interpreter. The
 * runtime clears it when it's destroyed or retired, so a callback into a reloaded script turns into a no-op
 * instead of a use-after-free.
 */
struct RuntimeToken {
	std::atomic<bool> alive {true};    ///< Cleared when the owning runtime dies or is retired
	u32 id = 0;                        ///< Same number as ScriptRuntime::schemaVersion()
	usize vm_index = 0;                ///< Interpreter the runtime lives on
};

/// The script call that's currently on this thread's stack
struct ScriptContext {
	toast::Box<toast::Node> node;           ///< Node whose script is running; empty outside script calls
	std::shared_ptr<RuntimeToken> token;    ///< That node's runtime token, empty for calls that have none
};

/**
 * @brief Returns the node whose script is running on this thread, or an empty box when no script is
 *
 * The data asset reader uses it to resolve node references relative to the caller, and the busy-interpreter
 * messages use it to name who asked.
 * @return Copy of the thread-local context's node
 * @threadsafe Thread-local; every thread sees its own.
 */
[[nodiscard]]
auto currentScriptNode() -> toast::Box<toast::Node>;

/**
 * @brief Returns this thread's full script context
 * @return Reference to thread-local storage; valid until the current ScriptNodeContextScope ends
 * @threadsafe Thread-local.
 */
[[nodiscard]]
auto currentScriptContext() -> const ScriptContext&;

/**
 * @brief RAII guard that sets the current script context and restores the previous one on exit
 *
 * Every entry into Lua (ScriptInstance::call(), LuaCallback::invoke(), script load) opens one, so nested calls
 * from one script into another node's script see the right node, and see the caller again once they return.
 */
class ScriptNodeContextScope {
public:
	/**
	 * @brief Makes `node` the current script node on this thread
	 * @param node Node whose code is about to run
	 * @param token Its runtime token; LuaCallback::capture() copies it so the captured function knows when to stop
	 */
	explicit ScriptNodeContextScope(toast::Box<toast::Node> node, std::shared_ptr<RuntimeToken> token = {}) noexcept;
	/// Restores the context that was current before this scope
	~ScriptNodeContextScope() noexcept;

	ScriptNodeContextScope(const ScriptNodeContextScope&) = delete;                       ///< Not copyable
	auto operator=(const ScriptNodeContextScope&) -> ScriptNodeContextScope& = delete;    ///< Not copyable
	ScriptNodeContextScope(ScriptNodeContextScope&&) = delete;                            ///< Not movable
	auto operator=(ScriptNodeContextScope&&) -> ScriptNodeContextScope& = delete;         ///< Not movable

private:
	ScriptContext m_previous;                                                             ///< Context to put back in the destructor
};

}

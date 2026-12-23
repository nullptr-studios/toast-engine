/**
 * @file lua_callback.cpp
 * @ingroup api_scripting
 */

#include "lua_callback.hpp"

#include "lua_state.hpp"
#include "lua_util.hpp"
#include "script_context.hpp"
#include "script_dispatch.hpp"

#include <toast/world/node.hpp>

namespace scripting {

/// State shared by every copy of one LuaCallback
struct LuaCallback::Shared {
	usize vm_index = 0;                                   ///< Interpreter that owns `ref`
	std::unique_ptr<luabridge::LuaRef> ref;               ///< Registry reference to the function, anchored on the main thread
	std::shared_ptr<RuntimeToken> token;                  ///< Token of the script that captured it; empty for non-script captures
	toast::Box<toast::Node> node;                         ///< Node made current while the function runs
	std::string name;                                     ///< Label for log messages

	Shared() = default;
	Shared(const Shared&) = delete;                       ///< Not copyable; share the pointer instead
	auto operator=(const Shared&) -> Shared& = delete;    ///< Not copyable

	/// Releases the registry reference on the owning interpreter, whichever thread drops the last copy
	~Shared() {
		if (ref) {
			// May be the last copy dying on any thread
			// retire or leak is crazy ngl
			LuaState::retireOrLeak(vm_index, [moved = std::move(ref)]() mutable { moved.reset(); });
		}
	}

	/// @return true while the reference exists and the capturing runtime hasn't died
	[[nodiscard]]
	auto alive() const noexcept -> bool {
		return ref != nullptr && (token == nullptr || token->alive.load(std::memory_order_acquire));
	}
};

LuaCallback::LuaCallback(std::shared_ptr<Shared> shared) noexcept : m_shared(std::move(shared)) { }

auto LuaCallback::capture(const luabridge::LuaRef& fn, std::string name) -> LuaCallback {
	if (!fn.isFunction()) {
		return {};
	}
	lua_State* source = fn.state();
	const std::optional<usize> index = LuaState::indexOf(source);
	if (!index.has_value() || !LuaState::exists()) {
		TOAST_WARN("Lua", "LuaCallback: '{}' does not belong to a pooled interpreter; ignoring", name);
		return {};
	}
	TOAST_LUA_ASSERT_OWNED(source);

	auto shared = std::make_shared<Shared>();
	shared->vm_index = *index;
	shared->ref = std::make_unique<luabridge::LuaRef>(fn);
	// coroutine can be collected so move the ref to the main thread
	lua_State* main_thread = LuaState::get().mainState(*index);
	if (shared->ref->state() != main_thread) {
		lua_checkstack(main_thread, 2);
		shared->ref->moveTo(main_thread);
	}
	const ScriptContext& context = currentScriptContext();
	shared->token = context.token;
	shared->node = context.node;
	shared->name = std::move(name);
	return LuaCallback(std::move(shared));
}

auto LuaCallback::interpreter() const noexcept -> std::optional<usize> {
	if (m_shared == nullptr) {
		return std::nullopt;
	}
	return m_shared->vm_index;
}

auto LuaCallback::alive() const noexcept -> bool {
	return m_shared != nullptr && m_shared->alive();
}

auto LuaCallback::invoke() const noexcept -> bool {
	std::optional<bool> unused;
	return execute(nullptr, false, unused, true);
}

auto LuaCallback::invokeBool() const noexcept -> std::optional<bool> {
	std::optional<bool> result;
	if (!execute(nullptr, true, result, false)) {
		return std::nullopt;
	}
	if (!result.has_value()) {
		TOAST_WARN("Lua", "{}: expected a boolean result", m_shared->name.empty() ? "callback" : m_shared->name);
	}
	return result;
}

auto LuaCallback::invokeWithArgument(const std::function<void(lua_State*)>& push_argument) const noexcept -> std::optional<bool> {
	std::optional<bool> result;
	if (!execute(&push_argument, true, result, false)) {
		return std::nullopt;
	}
	return result.value_or(false);
}

auto LuaCallback::execute(
    const std::function<void(lua_State*)>* push_argument, bool want_result, std::optional<bool>& result, bool allow_queue
) const noexcept -> bool {
	// copy so it survives if the last owner lets go mid call
	const std::shared_ptr<Shared> shared = m_shared;
	if (shared == nullptr || !shared->alive() || !LuaState::exists()) {
		return false;
	}

	// Only fire-and-forget calls may queue: a queued call can't hand a result or a borrowed argument back
	// to a caller who's already gone. If jobs for this interpreter are already queued, we queue behind
	// them instead of locking so calls to the same script keep their order.
	const bool can_queue = allow_queue && !want_result && push_argument == nullptr;
	LuaState::Lock guard;
	if (!can_queue || !ScriptDispatch::mustQueue(shared->vm_index)) {
		guard = LuaState::get().lock(shared->vm_index);
	}
	if (!guard) {
		if (can_queue) {
			ScriptDispatch::enqueue(shared->vm_index, [shared] { (void)LuaCallback(shared).invoke(); });
			return true;
		}
		TOAST_WARN("Lua", "{}: its interpreter is busy; the call was skipped", shared->name.empty() ? "callback" : shared->name);
		return false;
	}
	// lock() refuses instead of waiting when this thread already owns another interpreter (see
	// LuaState::lock), which is why an empty guard is a normal outcome and not an error. Liveness is checked
	// again under the lock because the runtime can be torn down while we waited.
	if (!shared->alive()) {
		return false;    // the runtime was torn down while this thread waited for the interpreter
	}

	const ScriptDepthGuard depth;
	if (!depth.allowed()) {
		TOAST_ERROR(
		    "Lua", "{}: script calls are nested too deep, possible call loop", shared->name.empty() ? "callback" : shared->name
		);
		return false;
	}

	lua_State* l = guard.state();
	const ScriptNodeContextScope context(shared->node, shared->token);
	shared->ref->push(l);
	int argument_count = 0;
	if (push_argument != nullptr) {
		(*push_argument)(l);
		argument_count = 1;
	}
	if (pcallTraceback(l, argument_count, want_result ? 1 : 0) != LUA_OK) {
		TOAST_ERROR("Lua", "Error in {}: {}", shared->name.empty() ? "callback" : shared->name, lua_tostring(l, -1));
		lua_pop(l, 1);
		return false;
	}
	if (want_result) {
		result = lua_isboolean(l, -1) ? std::optional<bool> {lua_toboolean(l, -1) != 0} : std::nullopt;
		lua_pop(l, 1);
	}
	return true;
}

}

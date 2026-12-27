/**
 * @file lua_util.cpp
 * @ingroup api_scripting
 */

#include "lua_util.hpp"

#include "debug/debug_block.hpp"
#include "debug/lua_debugger.hpp"
#include "scripting_params.hpp"

#include <lua.hpp>

namespace scripting {

namespace _detail {

/// Script calls currently nested on this thread
static thread_local int t_script_depth = 0;    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/**
 * @brief Message handler for pcallTraceback(): turns the error into "message + stack traceback"
 * @param state Interpreter with the error object at slot 1
 * @return 1, the traceback string
 */
static auto tracebackHandler(lua_State* state) -> int {
	const char* msg = lua_tostring(state, 1);
	debug::LuaDebugger::onError(state, msg);    // the failed call is still on the stack here, and not later
	luaL_traceback(state, state, msg != nullptr ? msg : "(error object is not a string)", 1);
	return 1;
}

}

using namespace _detail;

auto pcallTraceback(lua_State* state, int nargs, int nresults) noexcept -> int {
	const int handler_index = lua_gettop(state) - nargs;
	lua_pushcfunction(state, tracebackHandler);
	lua_insert(state, handler_index);
	const u32 crossings = debug::openCrossings();
	const int status = lua_pcall(state, nargs, nresults, handler_index);
	debug::dropCrossings(crossings);    // an error skips the destructors that would do it
	lua_remove(state, handler_index);
	return status;
}

ScriptDepthGuard::ScriptDepthGuard() noexcept : m_allowed(t_script_depth < scriptingParams().max_call_depth) {
	if (m_allowed) {
		++t_script_depth;
	}
}

ScriptDepthGuard::~ScriptDepthGuard() {
	if (m_allowed) {
		--t_script_depth;
	}
}

}

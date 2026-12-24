/**
 * @file lua_debugger.hpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief Stops, steps and inspects scripts on every interpreter
 * @ingroup api_scripting
 */

#pragma once

#include "breakpoints.hpp"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <toast/types.hpp>
#include <vector>

struct lua_State;
struct lua_Debug;

namespace scripting::debug {

/// One Lua function call of a stopped thread
struct Frame {
	int level = 0;           ///< Position from the innermost
	std::string source;      ///< Chunk name
	std::string function;    ///< Function name
	int line = 0;            ///< Line being run
};

/// A value as the client shows it
struct Variable {
	std::string name;          ///< Variable name or table key
	std::string value;         ///< Text; an error message when type is "error"
	std::string type;          ///< Lua type, "integer" for whole numbers, the class of an object, or "error"
	int reference = 0;         ///< Pass to expand() for its fields, 0 when it has none
	std::optional<u64> uid;    ///< Node or asset the value names
	std::string kind;          ///< DAP's name for what it is, for an icon: "data", "property", "method" or "class"
	bool read_only = false;    ///< assign() can't change it
	std::string path;          ///< Expression that reads it again in the same frame
};

/// What a value is to the engine
struct Description {
	std::optional<u64> uid;      ///< Node or asset it names
	std::string type;            ///< Class to show instead of the Lua type
	std::string text;            ///< Text to show instead of what `tostring` says
	bool has_members = false;    ///< The host lists members for it
};

/// Something a value has that `pairs` doesn't tell
struct Member {
	std::string name;         ///< Key that reads it
	std::string signature;    ///< Of a function, which isn't read then; empty for anything else
};

/// Why a thread stopped
enum class StopReason : u8 {
	breakpoint,    ///< A line or function breakpoint
	step,          ///< A step finished
	pause,         ///< pause() was called
	exception      ///< A script error, with breakOnErrors()
};

/// How far to run after a stop
enum class Step : u8 {
	none,    ///< Until something else stops it
	in,      ///< Next line, entering calls
	over,    ///< Next line of this function or its callers
	out      ///< Next line of a caller
};

/// A thread that stopped
struct Stop {
	StopReason reason = StopReason::pause;    ///< Why
	u64 thread = 0;                           ///< OS thread id
	usize vm = 0;                             ///< Interpreter index given to attach()
	std::string text;                         ///< Error message, if any
	std::vector<int> breakpoint_ids;          ///< Breakpoints that hit
};

/**
 * @brief The Lua debugger
 *
 * A stop is cooperative: the thread running the script parks inside the line hook and answers
 * questions there, because a `lua_State` may only be used by the thread that owns it. Only one stop
 * is reported at a time. Other interpreters park at their next Lua line, unreported, until it ends; if
 * one of those had something to report, it reports it then.
 *
 * With no breakpoint, step or pause active no hook is installed and scripts run at full speed.
 *
 * @code
 * debugger.attach(state, 0);
 * debugger.setBreakpoints("assets://player.lua", {{.id = 1, .line = 12}});
 * // on_stop is called from the script's thread, then from any other thread:
 * auto frames = debugger.stack(stop.thread);
 * debugger.resume(stop.thread, Step::over);
 * @endcode
 *
 * @threadsafe All members, unless noted.
 */
class LuaDebugger {
public:
	using OnStop = std::function<void(const Stop&)>;
	using OnLog = std::function<void(std::string_view text, std::string_view source, int line)>;

	/**
	 * @param on_stop  Told about every reported stop
	 * @param reader   Gives script text, to bind breakpoints
	 */
	LuaDebugger(OnStop on_stop, SourceReader reader);
	~LuaDebugger();
	LuaDebugger(const LuaDebugger&) = delete;
	auto operator=(const LuaDebugger&) -> LuaDebugger& = delete;

	/**
	 * @brief Starts debugging an interpreter
	 * @param main  Its main state, owned by the calling thread
	 * @param vm    Number to report in Stop::vm
	 */
	void attach(lua_State* main, usize vm);

	/**
	 * @brief Stops debugging an interpreter and puts its coroutine library back
	 * @param main  State given to attach(), owned by the calling thread
	 */
	void detach(lua_State* main);

	void onLog(OnLog on_log) { m_on_log = std::move(on_log); }

	using Describe = std::function<Description(lua_State*)>;
	using Members = std::function<std::vector<Member>(lua_State*)>;

	/// @param describe  Asked about tables with a metatable and userdata; may raise. Set it before attach()
	void onDescribe(Describe describe) { m_describe = std::move(describe); }

	/// @param members  Asked for values whose Description has members; may raise. Set it before attach()
	void onMembers(Members members) { m_members = std::move(members); }

	/// @copydoc BreakpointTable::setLines
	auto setBreakpoints(std::string source, std::vector<Breakpoint> points) -> std::vector<Bound>;
	/// @copydoc BreakpointTable::setFunctions
	auto setFunctionBreakpoints(std::vector<FunctionBreakpoint> points) -> std::vector<Bound>;
	/// Drops every breakpoint
	void clearBreakpoints();
	/// @copydoc BreakpointTable::rebind
	auto rebind(std::string_view source) -> std::vector<Bound>;

	/// @param enabled  Whether onError() stops
	void breakOnErrors(bool enabled) { m_break_on_errors = enabled; }

	/**
	 * @brief Reports a script error, from a message handler, while the failed frames still exist
	 * @param state    Interpreter that failed, owned by the calling thread
	 * @param message  Error text
	 */
	static void onError(lua_State* state, const char* message);

	/**
	 * @brief Lets scripts run without stopping, whatever is set, until turned off again
	 *
	 * Ending play uses it: the scripts that still run while the level goes away must not park.
	 *
	 * @param muted  Whether to ignore breakpoints, steps, pauses and errors
	 */
	void mute(bool muted) { m_muted = muted; }

	void pause();

	/**
	 * @brief Ends the current stop
	 * @param thread  Stopped thread the step applies to
	 * @param step    How far it should run
	 */
	void resume(u64 thread, Step step);

	void resumeAll();

	[[nodiscard]]
	auto stopped() const noexcept -> bool {
		return m_stopped;
	}

	auto threads() -> std::vector<u64>;

	/**
	 * @brief Tells whether the call a script is making should be stepped into
	 * @param state  Interpreter making the call
	 * @return true while a Step::in runs on it
	 */
	static auto stepInArmed(lua_State* state) -> bool;

	/**
	 * @name For debug_block.cpp
	 * Called on the thread that owns @p state; they do nothing on an interpreter that isn't attached.
	 * @{
	 */

	/// Makes the interpreter stop at its next line. Unlike Step::in it leaves alone what else this line calls
	static void armStepIn(lua_State* state);
	/// Forgets the step running on the interpreter
	static void cancelStep(lua_State* state);
	/// @return Number of active calls on a state
	static auto callDepth(lua_State* state) -> int;
	/// @return The OS id of this thread
	static auto currentThread() -> u64;

	/**
	 * @brief Lists the Lua frames that lead to the running C function, innermost first
	 * @param state        State running the function
	 * @param until        State where an outer call into C++ was made, null for every frame
	 * @param until_depth  callDepth() of that call
	 * @param add          Receives each frame
	 */
	static void callers(
	    lua_State* state, lua_State* until, int until_depth,
	    const std::function<void(std::string_view source, std::string_view function, int line)>& add
	);
	/// @}

	/**
	 * @name Inspection
	 * Run on the parked thread; throw std::runtime_error when @p thread isn't parked or doesn't answer in time.
	 * @{
	 */

	/// @return Lua frames, innermost first, through coroutines up to their resumers
	auto stack(u64 thread) -> std::vector<Frame>;
	/// @return Groups of a frame: Locals, Upvalues and `self` if there is one
	auto scopes(u64 thread, int level) -> std::vector<Variable>;
	/// @return What a reference contains
	auto expand(u64 thread, int reference) -> std::vector<Variable>;
	/// @return Value of an expression or statement; errors come back as a Variable of type "error"
	auto evaluate(u64 thread, int level, std::string_view expression) -> Variable;
	/// @return The new value of @p name inside @p reference, or an "error"
	auto assign(u64 thread, int reference, std::string_view name, std::string_view expression) -> Variable;
	/// @}

private:
	struct Vm;
	struct Parked;

	auto nameOf(lua_State* state, const lua_Debug& frame) -> std::string;

	static void hook(lua_State* state, lua_Debug* event);
	static auto resumeCoroutine(lua_State* state) -> int;
	static auto wrapCoroutine(lua_State* state) -> int;
	static auto callWrapped(lua_State* state) -> int;
	static auto vmOf(lua_State* state) -> Vm*;

	void onLine(Vm& vm, lua_State* state, int line);
	auto breakpointsAt(lua_State* state, int line) -> std::optional<Stop>;
	void park(Vm& vm, lua_State* state, Stop stop);
	void waitForOthers(Vm& vm, lua_State* state);
	void serve(Parked& parked, std::unique_lock<std::mutex>& lock);
	void release();
	void arm();
	template<typename F>
	auto ask(u64 thread, F question);

	OnStop m_on_stop;
	OnLog m_on_log;
	Describe m_describe;
	Members m_members;
	BreakpointTable m_table;
	std::atomic<bool> m_break_on_errors = false;
	std::atomic<bool> m_muted = false;
	std::atomic<bool> m_stopped = false;
	std::atomic<bool> m_pause = false;     ///< The next line stops
	std::atomic<int> m_next_reference = 1;

	std::mutex m_mutex;                    ///< Guards everything below
	std::condition_variable m_changed;
	std::map<lua_State*, std::unique_ptr<Vm>> m_vms;
	std::map<u64, Parked*> m_parked;       ///< By thread
	u64 m_generation = 0;                  ///< Bumped by resumeAll(), so stops waiting to be reported give up
};

}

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
	/// Every interpreter must be detached before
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

	/// @param on_log  Receives the text of breakpoints that log instead of stopping. Set it before attach()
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

	/// Stops the first script that reaches a line, does nothing during a stop
	void pause();

	/**
	 * @brief Ends the current stop
	 * @param thread  Stopped thread the step applies to
	 * @param step    How far it should run
	 */
	void resume(u64 thread, Step step);

	/// Ends the current stop and drops steps, a pending pause() and stops that wait to be reported
	void resumeAll();

	/// @return true from the moment a thread stops until it's resumed
	[[nodiscard]]
	auto stopped() const noexcept -> bool {
		return m_stopped;
	}

	/// @return OS ids of the parked threads, empty while nothing is stopped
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

	/**
	 * @brief Makes the interpreter stop at its next line
	 *
	 * Unlike Step::in it leaves alone what else this line calls.
	 *
	 * @param state  State on that interpreter
	 */
	static void armStepIn(lua_State* state);

	/**
	 * @brief Forgets the step running on the interpreter
	 * @param state  State on that interpreter
	 */
	static void cancelStep(lua_State* state);

	/**
	 * @brief Counts the active calls on a state
	 * @param state  Interpreter or coroutine
	 * @return Number of calls, C functions included
	 */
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

	/**
	 * @brief Lists the Lua frames of a thread
	 * @param thread  Parked thread
	 * @return Frames, innermost first, through coroutines up to their resumers
	 */
	auto stack(u64 thread) -> std::vector<Frame>;

	/**
	 * @brief Lists the groups of variables of a frame
	 * @param thread  Parked thread
	 * @param level   Frame::level
	 * @return Locals, Upvalues and `self`, the last two only if there are any
	 */
	auto scopes(u64 thread, int level) -> std::vector<Variable>;

	/**
	 * @brief Lists what a variable or group contains
	 * @param thread     Parked thread
	 * @param reference  Variable::reference from this stop
	 * @return Its fields or variables
	 */
	auto expand(u64 thread, int reference) -> std::vector<Variable>;

	/**
	 * @brief Runs an expression or statement inside a frame
	 * @param thread      Parked thread
	 * @param level       Frame::level
	 * @param expression  Lua code
	 * @return Its value; errors come back as a Variable of type "error"
	 */
	auto evaluate(u64 thread, int level, std::string_view expression) -> Variable;

	/**
	 * @brief Changes a variable or field
	 * @param thread      Parked thread
	 * @param reference   Variable::reference of what contains it
	 * @param name        Variable::name
	 * @param expression  Lua code of the new value
	 * @return The new value, or a Variable of type "error"
	 */
	auto assign(u64 thread, int reference, std::string_view name, std::string_view expression) -> Variable;
	/// @}

private:
	struct Vm;
	struct Parked;

	/**
	 * @brief Names the function of a frame
	 * @param state  State the frame is in
	 * @param frame  Frame with its source and line filled in
	 * @return Declared name, else the one Lua knows, else its line
	 */
	auto nameOf(lua_State* state, const lua_Debug& frame) -> std::string;

	/**
	 * @brief The line hook installed on every armed state
	 * @param state  State running the line
	 * @param event  What Lua reports
	 */
	static void hook(lua_State* state, lua_Debug* event);

	/**
	 * @brief Replaces `coroutine.resume`, to know which coroutines are running and hook them
	 * @param state  Caller, with the arguments of `resume`
	 * @return Number of results
	 */
	static auto resumeCoroutine(lua_State* state) -> int;

	/**
	 * @brief Replaces `coroutine.wrap`, so wrapped coroutines go through resumeCoroutine() too
	 * @param state  Caller, with the function to wrap
	 * @return Number of results
	 */
	static auto wrapCoroutine(lua_State* state) -> int;

	/**
	 * @brief The function wrapCoroutine() returns
	 * @param state  Caller, with the arguments for the coroutine
	 * @return Number of results; raises the coroutine's error like the original
	 */
	static auto callWrapped(lua_State* state) -> int;

	/**
	 * @brief Finds the interpreter a state belongs to
	 * @param state  Any of its states
	 * @return The interpreter, null if it isn't attached
	 */
	static auto vmOf(lua_State* state) -> Vm*;

	/**
	 * @brief Decides whether a line stops
	 * @param vm     Interpreter
	 * @param state  State running the line
	 * @param line   The line
	 */
	void onLine(Vm& vm, lua_State* state, int line);

	/**
	 * @brief Checks the breakpoints on a line and writes the messages of those that only log
	 * @param state  State running the line
	 * @param line   The line
	 * @return The stop to report, nothing if none hit
	 */
	auto breakpointsAt(lua_State* state, int line) -> std::optional<Stop>;

	/**
	 * @brief Reports a stop and keeps the thread here until it's resumed
	 * @param vm     Interpreter
	 * @param state  State that stopped
	 * @param stop   What to report; its thread and vm are filled in
	 */
	void park(Vm& vm, lua_State* state, Stop stop);

	/**
	 * @brief Keeps the thread here, unreported, while another one is stopped
	 * @param vm     Interpreter
	 * @param state  State running a line
	 */
	void waitForOthers(Vm& vm, lua_State* state);

	/**
	 * @brief Answers questions on a parked thread until it's released
	 * @param parked  This thread
	 * @param lock    Holds #m_mutex, released while a question runs
	 */
	void serve(Parked& parked, std::unique_lock<std::mutex>& lock);

	/// Ends the stop and lets every parked thread go. Needs #m_mutex
	void release();

	/// Installs or removes the hooks, depending on whether anything could stop. Needs #m_mutex
	void arm();

	/**
	 * @brief Runs a question on a parked thread and waits for the answer
	 * @tparam F       Callable that takes a Parked&
	 * @param thread    Parked thread
	 * @param question  What to run there
	 * @return What @p question returns
	 * @throws std::runtime_error  The thread isn't parked or doesn't answer in time
	 */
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
	std::atomic<bool> m_pause = false;    ///< The next line stops
	std::atomic<int> m_next_reference = 1;

	std::mutex m_mutex;                   ///< Guards everything below
	std::condition_variable m_changed;
	std::map<lua_State*, std::unique_ptr<Vm>> m_vms;
	std::map<u64, Parked*> m_parked;      ///< By thread
	u64 m_generation = 0;                 ///< Bumped by resumeAll(), so stops waiting to be reported give up
};

}

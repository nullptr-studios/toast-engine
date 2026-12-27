/**
 * @file lua_debugger.cpp
 * @ingroup api_scripting
 */

#include "lua_debugger.hpp"

#include "debug_block.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <format>
#include <future>
#include <lua.hpp>
#include <ranges>
#include <set>
#include <stdexcept>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <pthread.h>
#else
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace scripting::debug {

namespace _detail {

using namespace std::chrono_literals;

constexpr auto k_answer_timeout = 5s;    ///< An evaluated expression may never end
constexpr int k_max_children = 1000;     ///< Fields shown of one table
constexpr int k_stack_room = 32;         ///< Slots inspection needs
const char k_vm_key = 0;                 ///< Its address is the registry key of the Vm

/// A Lua frame that stays valid while its thread is parked
struct FrameRef {
	lua_State* state = nullptr;    ///< Coroutine the frame is in
	lua_Debug info {};             ///< From lua_getstack
};

/// What a variable reference points at
struct Reference {
	enum class Kind : u8 {
		locals,
		upvalues,
		value
	};
	Kind kind = Kind::value;
	int level = 0;               ///< Frame, for locals and upvalues
	int registry = LUA_NOREF;    ///< Registry slot of the value
	std::string path;            ///< Expression that reads the value, empty if there's none
};

/// Sets a flag for a scope
class Flag {
public:
	explicit Flag(bool& flag) : m_flag(flag), m_old(std::exchange(flag, true)) { }

	~Flag() { m_flag = m_old; }

	Flag(const Flag&) = delete;
	auto operator=(const Flag&) -> Flag& = delete;

private:
	bool& m_flag;
	bool m_old;
};

/// This thread runs Lua code of ours, a condition or a watch: don't stop in it
/// Not per interpreter, because that code can call a script in another one
static thread_local bool t_evaluating = false;

/// @return A chunk's name without the marker Lua puts in front
static auto sourceName(const lua_Debug& info) -> std::string_view {
	return info.source[0] == '=' || info.source[0] == '@' ? std::string_view(info.source + 1) : std::string_view(info.short_src);
}

/// @return Index of a local variable, the innermost if several share the name, 0 if there's none
static auto findLocal(const FrameRef& frame, const char* name) -> int {
	int found = 0;
	for (int n = 1; const char* local = lua_getlocal(frame.state, &frame.info, n); ++n) {
		lua_pop(frame.state, 1);
		if (std::strcmp(local, name) == 0) {
			found = n;
		}
	}
	return found;
}

/// Pushes a local on @p to. @return false, pushing nothing, if there's none
static auto pushLocal(lua_State* to, const FrameRef& frame, const char* name) -> bool {
	const int n = findLocal(frame, name);
	if (n == 0) {
		return false;
	}
	lua_getlocal(frame.state, &frame.info, n);
	if (frame.state != to) {
		lua_xmove(frame.state, to, 1);
	}
	return true;
}

/// Pushes the function a frame runs on @p to
static void pushFunction(lua_State* to, const FrameRef& frame) {
	lua_Debug info = frame.info;
	lua_getinfo(frame.state, "f", &info);
	if (frame.state != to) {
		lua_xmove(frame.state, to, 1);
	}
}

/// @return Index of an upvalue of the function at the top of the stack, 0 if there's none
static auto findUpvalue(lua_State* state, const char* name) -> int {
	for (int n = 1; const char* upvalue = lua_getupvalue(state, -1, n); ++n) {
		lua_pop(state, 1);
		if (std::strcmp(upvalue, name) == 0) {
			return n;
		}
	}
	return 0;
}

/// Pushes an upvalue of a frame. @return false, pushing nothing, if there's none
static auto pushUpvalue(lua_State* to, const FrameRef& frame, const char* name) -> bool {
	pushFunction(to, frame);
	const int n = findUpvalue(to, name);
	if (n != 0) {
		lua_getupvalue(to, -1, n);
	}
	lua_remove(to, n != 0 ? -2 : -1);
	return n != 0;
}

/// Pops a value into a local or upvalue. @return false if there's no such variable, the value is popped anyway
static auto popInto(lua_State* from, const FrameRef& frame, const char* name) -> bool {
	if (const int local = findLocal(frame, name); local != 0) {
		if (frame.state != from) {
			lua_xmove(from, frame.state, 1);
		}
		lua_setlocal(frame.state, &frame.info, local);
		return true;
	}
	pushFunction(from, frame);
	const int upvalue = findUpvalue(from, name);
	lua_insert(from, -2);
	if (upvalue != 0) {
		lua_setupvalue(from, -2, upvalue);
		lua_pop(from, 1);
		return true;
	}
	lua_pop(from, 2);
	return false;
}

/// Pushes the globals a frame sees
static void pushGlobals(lua_State* to, const FrameRef* frame) {
	if (frame == nullptr || !pushUpvalue(to, *frame, "_ENV")) {
		lua_pushglobaltable(to);
	}
}

/// `__index` of the environment expressions run in. Upvalue 1 is a `const FrameRef*`, null once the evaluation ended
static auto environmentIndex(lua_State* state) -> int {
	const auto* frame = *static_cast<const FrameRef**>(lua_touserdata(state, lua_upvalueindex(1)));
	if (frame != nullptr && lua_type(state, 2) == LUA_TSTRING) {
		const char* name = lua_tostring(state, 2);
		if (pushLocal(state, *frame, name) || pushUpvalue(state, *frame, name)) {
			return 1;
		}
	}
	pushGlobals(state, frame);
	lua_pushvalue(state, 2);
	lua_gettable(state, -2);
	return 1;
}

/// `__newindex` of the same environment
static auto environmentNewIndex(lua_State* state) -> int {
	const auto* frame = *static_cast<const FrameRef**>(lua_touserdata(state, lua_upvalueindex(1)));
	if (frame != nullptr && lua_type(state, 2) == LUA_TSTRING) {
		lua_pushvalue(state, 3);
		if (popInto(state, *frame, lua_tostring(state, 2))) {
			return 0;
		}
	}
	pushGlobals(state, frame);
	lua_insert(state, 2);
	lua_settable(state, 2);
	return 0;
}

/**
 * @brief Runs an expression or statement as if it were written inside a frame
 * @param state       Interpreter to run on
 * @param frame       Frame whose variables it sees
 * @param expression  Lua code
 * @return true with the value pushed, or false with the error message pushed
 */
static auto run(lua_State* state, const FrameRef& frame, std::string_view expression) -> bool {
	auto** box = static_cast<const FrameRef**>(lua_newuserdatauv(state, sizeof(const FrameRef*), 0));
	*box = &frame;

	const std::string returned = std::format("return {}", expression);
	if (luaL_loadbufferx(state, returned.data(), returned.size(), "=expression", "t") != LUA_OK) {
		lua_pop(state, 1);
		if (luaL_loadbufferx(state, expression.data(), expression.size(), "=expression", "t") != LUA_OK) {
			lua_remove(state, -2);
			return false;
		}
	}

	lua_newtable(state);
	lua_newtable(state);
	lua_pushvalue(state, -4);
	lua_pushcclosure(state, environmentIndex, 1);
	lua_setfield(state, -2, "__index");
	lua_pushvalue(state, -4);
	lua_pushcclosure(state, environmentNewIndex, 1);
	lua_setfield(state, -2, "__newindex");
	lua_setmetatable(state, -2);
	lua_setupvalue(state, -2, 1);

	const bool ok = lua_pcall(state, 0, 1, 0) == LUA_OK;
	*box = nullptr;    // a function the expression stored somewhere keeps this environment
	lua_remove(state, -2);
	return ok;
}

/// Pops a value and returns its text, calling `__tostring` if it has one
static auto popText(lua_State* state) -> std::string {
	lua_pushcfunction(state, [](lua_State* l) -> int {
		luaL_tolstring(l, 1, nullptr);
		return 1;
	});
	lua_insert(state, -2);
	lua_pcall(state, 1, 1, 0);
	usize length = 0;
	const char* text = lua_tolstring(state, -1, &length);
	std::string result = text != nullptr ? std::string(text, length) : std::string("?");
	lua_pop(state, 1);
	return result;
}

/// @return `0.2` for the double a C++ float of 0.2 becomes, empty if the number didn't come from a float
static auto shortFloat(lua_Number number) -> std::string {
	const auto single = static_cast<float>(number);
	if (!std::isfinite(single) || static_cast<lua_Number>(single) != number) {
		return {};
	}
	std::string text = std::format("{}", single);
	return text.find_first_of(".e") == std::string::npos ? text + ".0" : text;
}

/// @return Lua source for a string
static auto quoteText(std::string_view text) -> std::string {
	std::string result = "\"";
	for (const char c : text) {
		switch (c) {
			case '"': result += "\\\""; break;
			case '\\': result += "\\\\"; break;
			case '\n': result += "\\n"; break;
			case '\r': result += "\\r"; break;
			case '\t': result += "\\t"; break;
			default: result += c;
		}
	}
	return result + '"';
}

/// @return @p text without the address Lua and LuaBridge end it with: `file (00007FF8...)`, `Signal: 0x01f9...`
static auto withoutAddress(std::string text) -> std::string {
	constexpr usize k_shortest = 6;
	const usize mark = text.find_last_of(":(");
	if (mark == std::string::npos || mark == 0) {
		return text;
	}
	std::string_view rest = std::string_view(text).substr(mark + 1);
	if (text[mark] == '(' && rest.ends_with(')')) {
		rest.remove_suffix(1);
	}
	rest.remove_prefix(std::min(rest.find_first_not_of(' '), rest.size()));
	if (rest.starts_with("0x")) {
		rest.remove_prefix(2);
	}
	if (rest.size() < k_shortest ||
	    !std::ranges::all_of(rest, [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; })) {
		return text;
	}
	text.resize(mark);
	text.resize(text.find_last_not_of(' ') + 1);
	return text;
}

/// @return Expression for a field of @p parent, empty if there's none; @p key is from keyName()
static auto fieldPath(const std::string& parent, const std::string& key, bool readable) -> std::string {
	constexpr std::array k_reserved {"and",      "break",  "do",   "else", "elseif", "end",  "false", "for",
	                                 "function", "goto",   "if",   "in",   "local",  "nil",  "not",   "or",
	                                 "repeat",   "return", "then", "true", "until",  "while"};
	if (parent.empty() || !readable) {
		return {};
	}
	if (key.starts_with('[')) {
		return parent + key;
	}
	return std::ranges::contains(k_reserved, key) ? std::format("{}[{}]", parent, quoteText(key))
	                                              : std::format("{}.{}", parent, key);
}

/// @return @p expression so that a field can be written after it
static auto wrapped(const std::string& expression) -> std::string {
	const auto plain = [](char c) {
		return std::isalnum(static_cast<unsigned char>(c)) != 0 || std::strchr("_.[]\"", c) != nullptr;
	};
	const bool name = !expression.empty() && (std::isalpha(static_cast<unsigned char>(expression[0])) != 0 || expression[0] == '_');
	return name && std::ranges::all_of(expression, plain) ? expression : std::format("({})", expression);
}

/// @return The key name a client sees for the value at @p index, which is left alone
static auto keyName(lua_State* state, int index) -> std::string {
	lua_pushvalue(state, index);
	const bool is_string = lua_type(state, -1) == LUA_TSTRING;
	std::string text = popText(state);
	if (!is_string) {
		return std::format("[{}]", withoutAddress(std::move(text)));
	}
	const auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; };
	const bool identifier =
	    !text.empty() && std::ranges::all_of(text, word) && std::isdigit(static_cast<unsigned char>(text[0])) == 0;
	return identifier ? text : std::format("[{}]", quoteText(text));
}

/// Pushes the key keyName() made @p name from. @return false if it isn't a string or integer key
static auto pushKey(lua_State* state, std::string_view name) -> bool {
	if (!name.starts_with('[')) {
		lua_pushlstring(state, name.data(), name.size());
		return true;
	}
	const std::string code = std::format("return {}", name.substr(1, name.size() - 2));
	if (luaL_loadbufferx(state, code.data(), code.size(), "=key", "t") != LUA_OK || lua_pcall(state, 0, 1, 0) != LUA_OK ||
	    (lua_isinteger(state, -1) == 0 && lua_type(state, -1) != LUA_TSTRING)) {
		lua_pop(state, 1);
		return false;
	}
	return true;
}

/// Pops an error message into a Variable
static auto popError(lua_State* state) -> Variable {
	Variable result;
	result.value = popText(state);
	result.type = "error";
	return result;
}

}

using namespace _detail;

/// One attached interpreter
struct LuaDebugger::Vm {
	LuaDebugger* owner = nullptr;
	lua_State* main = nullptr;
	usize index = 0;
	std::vector<lua_State*> running;       ///< Coroutines being resumed
	std::atomic<bool> armed = false;       ///< Hooks are installed
	std::atomic<bool> stepping = false;    ///< The fields below apply
	Step step = Step::none;                ///< Written only while this interpreter's thread is parked
	lua_State* step_state = nullptr;       ///< Coroutine the step began in
	int step_depth = 0;                    ///< Its depth then
	bool announce = false;                 ///< The step came from resume(), so it may also go into a C++ call

	                                       /// @return States with frames below @p state, innermost first, @p state included
	auto chain(lua_State* state) const -> std::vector<lua_State*> {
		std::vector<lua_State*> result {state};
		for (lua_State* coroutine : std::views::reverse(running)) {
			if (coroutine != state) {
				result.push_back(coroutine);
			}
		}
		if (main != state) {
			result.push_back(main);
		}
		return result;
	}
};

struct LuaDebugger::Parked {
	Vm& vm;
	lua_State* state;
	u64 thread = currentThread();
	int depth = 0;                                    ///< Of state
	std::vector<FrameRef> frames;                     ///< Lua frames, innermost first
	std::deque<std::function<void(Parked&)>> jobs;    ///< Questions to answer
	std::map<int, Reference> references;              ///< Handed out during this stop
	bool released = false;

	Parked(Vm& owner, lua_State* l) : vm(owner), state(l), depth(callDepth(l)) {
		luaL_checkstack(l, k_stack_room, nullptr);
		for (lua_State* each : vm.chain(l)) {
			FrameRef frame {.state = each};
			for (int level = 0; lua_getstack(each, level, &frame.info) != 0; ++level) {
				lua_getinfo(each, "Sl", &frame.info);
				if (frame.info.currentline >= 0) {
					frames.push_back(frame);
				}
			}
		}
	}

	~Parked() {
		for (const auto& [id, reference] : references) {
			luaL_unref(state, LUA_REGISTRYINDEX, reference.registry);
		}
	}

	Parked(const Parked&) = delete;
	auto operator=(const Parked&) -> Parked& = delete;

	auto frame(int level) -> const FrameRef& {
		if (level < 0 || static_cast<usize>(level) >= frames.size()) {
			throw std::runtime_error("No such frame");
		}
		return frames[static_cast<usize>(level)];
	}

	auto reference(int id) -> const Reference& {
		const auto found = references.find(id);
		if (found == references.end()) {
			throw std::runtime_error("This variable is from an earlier stop");
		}
		return found->second;
	}

	auto remember(Reference reference) -> int {
		const int id = vm.owner->m_next_reference++;
		references.emplace(id, std::move(reference));
		return id;
	}

	/// @return What the host says about the value on top of the stack, nothing if it raises
	template<typename Answer>
	auto askHost(const std::function<Answer(lua_State*)>& ask) -> Answer {
		struct Question {
			const std::function<Answer(lua_State*)>& ask;
			Answer answer;
		} question {.ask = ask, .answer = {}};

		if (!ask) {
			return {};
		}

		// the host may raise a Lua error, which would jump out of the hook and leave m_parked pointing at nothing
		lua_pushcfunction(state, [](lua_State* l) -> int {
			auto* asked = static_cast<Question*>(lua_touserdata(l, 2));
			lua_settop(l, 1);
			asked->answer = asked->ask(l);
			return 0;
		});
		lua_pushvalue(state, -2);
		lua_pushlightuserdata(state, &question);
		if (lua_pcall(state, 2, 0, 0) != LUA_OK) {
			lua_pop(state, 1);
			return {};
		}
		return std::move(question.answer);
	}

	/// @return Description of the value on top of the stack
	auto describe(int type) -> Description {
		const bool is_object = type == LUA_TUSERDATA || type == LUA_TLIGHTUSERDATA;
		if (!is_object) {
			if (type != LUA_TTABLE || lua_getmetatable(state, -1) == 0) {
				return {};
			}
			lua_pop(state, 1);
		}
		Description result = askHost(vm.owner->m_describe);
		if (result.type.empty() && type != LUA_TLIGHTUSERDATA) {
			if (const int name = luaL_getmetafield(state, -1, "__name"); name != LUA_TNIL) {
				if (name == LUA_TSTRING) {
					result.type = lua_tostring(state, -1);
				}
				lua_pop(state, 1);
			}
		}
		return result;
	}

	auto hasMetafield(const char* name) const -> bool {
		if (luaL_getmetafield(state, -1, name) == LUA_TNIL) {
			return false;
		}
		lua_pop(state, 1);
		return true;
	}

	/**
	 * @brief Pops a value and describes it
	 * @param name  What the client sees
	 * @param path  Expression that reads it, empty if there's none
	 */
	auto pop(std::string name, std::string path) -> Variable {
		Variable result;
		result.name = std::move(name);
		result.path = std::move(path);
		const int type = lua_type(state, -1);
		result.kind = type == LUA_TFUNCTION ? "method" : "data";
		Description known = describe(type);
		result.uid = known.uid;
		if (!known.type.empty()) {
			result.type = known.type;
		} else {
			result.type = lua_isinteger(state, -1) != 0 ? "integer" : lua_typename(state, type);
		}
		if (type == LUA_TTABLE || known.has_members || (type == LUA_TUSERDATA && hasMetafield("__pairs"))) {
			lua_pushvalue(state, -1);
			result.reference = remember({.registry = luaL_ref(state, LUA_REGISTRYINDEX), .path = wrapped(result.path)});
		}

		if (!known.text.empty()) {
			result.value = std::move(known.text);
			lua_pop(state, 1);
		} else if (type == LUA_TTABLE && !hasMetafield("__tostring")) {
			const auto length = lua_rawlen(state, -1);
			result.value = length > 0 ? std::format("table[{}]", length) : "table";
			lua_pop(state, 1);
		} else if (type == LUA_TFUNCTION) {
			lua_Debug info;
			lua_getinfo(state, ">S", &info);
			result.value = info.linedefined > 0 ? std::format("function {}:{}", sourceName(info), info.linedefined) : "C function";
		} else if (type == LUA_TTHREAD) {
			result.value = "coroutine";
			lua_pop(state, 1);
		} else {
			const std::string number =
			    type == LUA_TNUMBER && lua_isinteger(state, -1) == 0 ? shortFloat(lua_tonumber(state, -1)) : std::string();
			result.value = popText(state);
			if (!number.empty()) {
				result.value = number;
			} else if (type == LUA_TSTRING) {
				result.value = quoteText(result.value);
			} else if (type == LUA_TUSERDATA || type == LUA_TLIGHTUSERDATA) {
				result.value = withoutAddress(std::move(result.value));
			}
		}
		return result;
	}

	/// @return Whether the function of @p from has variables of an outer one, besides the globals
	[[nodiscard]]
	auto hasUpvalues(const FrameRef& from) const -> bool {
		pushFunction(state, from);
		bool found = false;
		for (int n = 1; const char* name = lua_getupvalue(state, -1, n); ++n) {
			found = found || (name[0] != '\0' && name[0] != '(' && std::strcmp(name, "_ENV") != 0);
			lua_pop(state, 1);
		}
		lua_pop(state, 1);
		return found;
	}

	auto variables(const Reference& group) -> std::vector<Variable> {
		std::vector<Variable> result;
		const FrameRef& from = frame(group.level);
		const auto add = [&](const char* name) {
			// an inner variable hides an outer one of the same name
			std::erase_if(result, [&](const Variable& old) { return old.name == name; });
			result.push_back(pop(name, name));
		};
		if (group.kind == Reference::Kind::locals) {
			for (int n = 1; const char* name = lua_getlocal(from.state, &from.info, n); ++n) {
				if (from.state != state) {
					lua_xmove(from.state, state, 1);
				}
				if (name[0] == '(') {
					lua_pop(state, 1);
				} else {
					add(name);
				}
			}
			return result;
		}
		pushFunction(state, from);
		for (int n = 1; const char* name = lua_getupvalue(state, -1, n); ++n) {
			if (name[0] == '\0' || name[0] == '(' || std::strcmp(name, "_ENV") == 0) {
				lua_pop(state, 1);
			} else {
				add(name);
			}
		}
		lua_pop(state, 1);
		return result;
	}

	auto fields(const Reference& value) -> std::vector<Variable> {
		// copy the pairs out first: describing one can run __tostring, which may change the table
		lua_pushcfunction(state, [](lua_State* l) -> int {
			lua_newtable(l);
			lua_getglobal(l, "next");
			lua_pushvalue(l, 1);
			lua_pushnil(l);
			if (luaL_getmetafield(l, 1, "__pairs") != LUA_TNIL) {
				lua_replace(l, 3);
				lua_settop(l, 3);
				lua_pushvalue(l, 1);
				lua_call(l, 1, 3);
			} else if (lua_istable(l, 1) == 0) {
				lua_settop(l, 2);
				return 1;    // an object, the host lists its members
			}
			// 1 value, 2 pairs, 3 next, 4 state, 5 key
			for (int n = 0; n < k_max_children * 2; n += 2) {
				lua_pushvalue(l, 3);
				lua_pushvalue(l, 4);
				lua_pushvalue(l, 5);
				lua_call(l, 2, 2);
				if (lua_isnil(l, -2)) {
					break;
				}
				lua_rawseti(l, 2, n + 2);
				lua_pushvalue(l, -1);
				lua_rawseti(l, 2, n + 1);
				lua_replace(l, 5);
			}
			lua_settop(l, 2);
			return 1;
		});
		lua_rawgeti(state, LUA_REGISTRYINDEX, value.registry);
		if (lua_pcall(state, 1, 1, 0) != LUA_OK) {
			return {popError(state)};
		}

		std::vector<std::pair<lua_Integer, Variable>> items;
		std::vector<Variable> named;
		const auto count = static_cast<int>(lua_rawlen(state, -1));
		for (int n = 1; n < count; n += 2) {
			lua_rawgeti(state, -1, n);
			std::string name = keyName(state, -1);
			const int key = lua_type(state, -1);
			std::string path = fieldPath(value.path, name, key == LUA_TSTRING || key == LUA_TNUMBER || key == LUA_TBOOLEAN);
			const bool is_item = lua_isinteger(state, -1) != 0;
			const lua_Integer item = lua_tointeger(state, -1);
			lua_pop(state, 1);
			lua_rawgeti(state, -1, n + 1);
			if (is_item) {
				items.emplace_back(item, pop(std::move(name), std::move(path)));
			} else {
				named.push_back(pop(std::move(name), std::move(path)));
			}
		}
		lua_pop(state, 1);

		std::ranges::sort(items, {}, &std::pair<lua_Integer, Variable>::first);
		std::ranges::sort(named, {}, [](const Variable& each) { return std::pair(each.type == "function", each.name); });
		std::vector<Variable> result;
		result.reserve(items.size() + named.size());
		for (auto& [index, item] : items) {
			result.push_back(std::move(item));
		}
		std::ranges::move(named, std::back_inserter(result));
		addMembers(value, result);
		for (Variable& each : result) {
			if (each.kind == "data") {
				each.kind = "property";
			}
		}
		return result;
	}

	/// Adds what the host knows a value to have to its own fields
	void addMembers(const Reference& value, std::vector<Variable>& fields) {
		lua_rawgeti(state, LUA_REGISTRYINDEX, value.registry);
		if (!describe(lua_type(state, -1)).has_members) {
			lua_pop(state, 1);
			return;
		}
		std::vector<Member> members = askHost(vm.owner->m_members);
		lua_pop(state, 1);

		std::set<std::string> known;
		for (const Variable& each : fields) {
			known.insert(each.name);
		}
		for (Member& member : members) {
			if (!known.insert(member.name).second) {
				continue;
			}
			std::string path = fieldPath(value.path, member.name, true);
			if (!member.signature.empty()) {
				Variable method;
				method.name = std::move(member.name);
				method.value = std::move(member.signature);
				method.type = "function";
				method.kind = "method";
				method.read_only = true;
				method.path = std::move(path);
				fields.push_back(std::move(method));
				continue;
			}
			lua_pushcfunction(state, [](lua_State* l) -> int {
				lua_gettable(l, 1);
				return 1;
			});
			lua_rawgeti(state, LUA_REGISTRYINDEX, value.registry);
			lua_pushlstring(state, member.name.data(), member.name.size());
			if (lua_pcall(state, 2, 1, 0) == LUA_OK) {
				fields.push_back(pop(std::move(member.name), std::move(path)));
			} else {
				fields.push_back(popError(state));
				fields.back().name = std::move(member.name);
			}
		}
	}
};

LuaDebugger::LuaDebugger(OnStop on_stop, SourceReader reader) : m_on_stop(std::move(on_stop)), m_table(std::move(reader)) { }

LuaDebugger::~LuaDebugger() = default;

auto LuaDebugger::vmOf(lua_State* state) -> Vm* {
	lua_rawgetp(state, LUA_REGISTRYINDEX, &k_vm_key);
	auto* vm = static_cast<Vm*>(lua_touserdata(state, -1));
	lua_pop(state, 1);
	return vm;
}

void LuaDebugger::attach(lua_State* main, usize vm) {
	auto entry = std::make_unique<Vm>();
	entry->owner = this;
	entry->main = main;
	entry->index = vm;

	luaL_checkstack(main, k_stack_room, nullptr);
	lua_pushlightuserdata(main, entry.get());
	lua_rawsetp(main, LUA_REGISTRYINDEX, &k_vm_key);

	// a hook belongs to one coroutine
	if (lua_getglobal(main, "coroutine") == LUA_TTABLE) {
		lua_getfield(main, -1, "resume");
		lua_pushcclosure(main, resumeCoroutine, 1);
		lua_setfield(main, -2, "resume");
		lua_getfield(main, -1, "wrap");
		lua_pushcclosure(main, wrapCoroutine, 1);
		lua_setfield(main, -2, "wrap");
	}
	lua_pop(main, 1);

	const std::scoped_lock lock(m_mutex);
	m_vms[main] = std::move(entry);
	arm();
}

void LuaDebugger::detach(lua_State* main) {
	if (lua_getglobal(main, "coroutine") == LUA_TTABLE) {
		for (const char* name : {"resume", "wrap"}) {
			// a script may have replaced it since
			lua_getfield(main, -1, name);
			const lua_CFunction ours = lua_tocfunction(main, -1);
			if ((ours == resumeCoroutine || ours == wrapCoroutine) && lua_getupvalue(main, -1, 1) != nullptr) {
				lua_setfield(main, -3, name);
			}
			lua_pop(main, 1);
		}
	}
	lua_pop(main, 1);
	lua_pushnil(main);
	lua_rawsetp(main, LUA_REGISTRYINDEX, &k_vm_key);

	const std::scoped_lock lock(m_mutex);
	lua_sethook(main, nullptr, 0, 0);
	m_vms.erase(main);
}

auto LuaDebugger::resumeCoroutine(lua_State* state) -> int {
	Vm* vm = vmOf(state);
	lua_State* coroutine = lua_tothread(state, 1);
	const bool track = vm != nullptr && coroutine != nullptr;
	usize depth = 0;
	if (track) {
		const std::scoped_lock lock(vm->owner->m_mutex);
		depth = vm->running.size();
		vm->running.push_back(coroutine);
		lua_sethook(coroutine, vm->armed ? hook : nullptr, vm->armed ? LUA_MASKLINE : 0, 0);
	}
	lua_pushvalue(state, lua_upvalueindex(1));
	lua_insert(state, 1);
	lua_call(state, lua_gettop(state) - 1, LUA_MULTRET);
	if (track) {
		const std::scoped_lock lock(vm->owner->m_mutex);
		vm->running.resize(depth);
	}
	return lua_gettop(state);
}

auto LuaDebugger::wrapCoroutine(lua_State* state) -> int {
	luaL_checktype(state, 1, LUA_TFUNCTION);
	lua_State* coroutine = lua_newthread(state);
	lua_pushvalue(state, 1);
	lua_xmove(state, coroutine, 1);
	// the wrapper needs resume's bookkeeping
	// it calls whatever `coroutine.resume` attach() installed
	lua_getglobal(state, "coroutine");
	lua_getfield(state, -1, "resume");
	lua_remove(state, -2);
	lua_pushcclosure(state, callWrapped, 2);
	return 1;
}

auto LuaDebugger::callWrapped(lua_State* state) -> int {
	const int arguments = lua_gettop(state);
	lua_pushvalue(state, lua_upvalueindex(2));
	lua_pushvalue(state, lua_upvalueindex(1));
	lua_rotate(state, 1, 2);
	lua_call(state, arguments + 1, LUA_MULTRET);
	if (lua_toboolean(state, 1) != 0) {
		return lua_gettop(state) - 1;
	}
	// what the original does
	// close it and say where the call was
	lua_State* coroutine = lua_tothread(state, lua_upvalueindex(1));
	if (const int status = lua_status(coroutine); status != LUA_OK && status != LUA_YIELD) {
		lua_closethread(coroutine, state);
	}
	lua_settop(state, 2);
	if (lua_type(state, 2) == LUA_TSTRING) {
		luaL_where(state, 1);
		lua_insert(state, 2);
		lua_concat(state, 2);
	}
	return lua_error(state);
}

void LuaDebugger::arm() {
	const bool everywhere = m_stopped || m_pause || !m_table.snapshot()->sources.empty();
	for (const auto& [main, vm] : m_vms) {
		vm->armed = everywhere || vm->stepping;
		// Lua allows setting a hook while the state runs
		// that's how pause() reaches an endless loop
		const int mask = vm->armed ? LUA_MASKLINE : 0;
		const auto set = [&](lua_State* state) {
			if (lua_gethookmask(state) != mask) {
				lua_sethook(state, vm->armed ? hook : nullptr, mask, 0);
			}
		};
		set(main);
		std::ranges::for_each(vm->running, set);
	}
}

void LuaDebugger::hook(lua_State* state, lua_Debug* event) {
	Vm* vm = vmOf(state);
	if (vm == nullptr) {
		lua_sethook(state, nullptr, 0, 0);    // a coroutine that outlived the session
		return;
	}
	if (event->event == LUA_HOOKLINE && !t_evaluating) {
		vm->owner->onLine(*vm, state, event->currentline);
	}
}

void LuaDebugger::onLine(Vm& vm, lua_State* state, int line) {
	if (m_stopped) {
		waitForOthers(vm, state);
	}
	if (vm.stepping && stepForgotten()) {
		cancelStep(state);
	}
	if (m_muted) {
		return;
	}

	const auto step_finished = [&] {
		if (!vm.stepping) {
			return false;
		}
		if (vm.step == Step::in) {
			return true;
		}
		if (state == vm.step_state) {
			return vm.step == Step::over ? callDepth(state) <= vm.step_depth : callDepth(state) < vm.step_depth;
		}
		// in another coroutine
		// it's a callee unless the one we stepped from yielded or ended
		return vm.step_state != vm.main && !std::ranges::contains(vm.running, vm.step_state);
	};

	if (auto stop = breakpointsAt(state, line)) {
		park(vm, state, std::move(*stop));
	} else if (step_finished()) {
		park(vm, state, {.reason = StopReason::step, .text = {}, .breakpoint_ids = {}});
	} else if (m_pause) {
		park(vm, state, {.reason = StopReason::pause, .text = {}, .breakpoint_ids = {}});
	}
}

auto LuaDebugger::breakpointsAt(lua_State* state, int line) -> std::optional<Stop> {
	const auto table = m_table.snapshot();
	if (!table->mayHit(line)) {
		return std::nullopt;
	}
	FrameRef frame {.state = state};
	lua_getstack(state, 0, &frame.info);
	lua_getinfo(state, "Sl", &frame.info);
	const auto source = table->sources.find(sourceName(frame.info));
	if (source == table->sources.end()) {
		return std::nullopt;
	}

	const Flag evaluating(t_evaluating);
	luaL_checkstack(state, k_stack_room, nullptr);
	std::optional<Stop> stop;
	const auto [first, last] = source->second.equal_range(line);
	for (auto each = first; each != last; ++each) {
		const Breakpoint& point = each->second.request;
		std::string problem;
		if (!point.condition.empty()) {
			if (!run(state, frame, point.condition)) {
				problem = std::format("Condition failed: {}", popText(state));
			} else {
				const bool holds = lua_toboolean(state, -1) != 0;
				lua_pop(state, 1);
				if (!holds) {
					continue;
				}
			}
		}
		if (const int hits = ++*each->second.hits; !hitConditionMet(point.hit_condition, hits)) {
			continue;
		}
		if (!point.log_message.empty() && problem.empty()) {
			std::string text;
			std::string_view rest = point.log_message;
			while (!rest.empty()) {
				const usize open = rest.find('{');
				const usize close = open == std::string_view::npos ? open : rest.find('}', open);
				text += rest.substr(0, close == std::string_view::npos ? close : open);
				if (close == std::string_view::npos) {
					break;
				}
				(void)run(state, frame, rest.substr(open + 1, close - open - 1));
				text += popText(state);
				rest.remove_prefix(close + 1);
			}
			if (m_on_log) {
				m_on_log(text, source->first, line);
			}
			continue;
		}
		if (!stop) {
			stop = Stop {.reason = StopReason::breakpoint, .text = {}, .breakpoint_ids = {}};
		}
		stop->breakpoint_ids.push_back(point.id);
		if (!problem.empty()) {
			stop->text = std::move(problem);
		}
	}
	return stop;
}

void LuaDebugger::onError(lua_State* state, const char* message) {
	Vm* vm = vmOf(state);
	if (vm == nullptr || t_evaluating || !vm->owner->m_break_on_errors || vm->owner->m_muted) {
		return;
	}
	vm->owner->park(*vm, state, {.reason = StopReason::exception, .text = message != nullptr ? message : "", .breakpoint_ids = {}});
}

void LuaDebugger::park(Vm& vm, lua_State* state, Stop stop) {
	Parked self(vm, state);
	stop.thread = self.thread;
	stop.vm = vm.index;

	std::unique_lock lock(m_mutex);
	const u64 generation = m_generation;
	while (m_stopped) {
		serve(self, lock);
		if (m_generation != generation) {
			return;
		}
	}
	// the session may have ended since the caller decided to stop and then nobody would resume us
	if (m_muted) {
		return;
	}
	m_stopped = true;
	m_pause = false;
	for (const auto& [main, each] : m_vms) {
		each->stepping = false;
	}
	m_parked[self.thread] = &self;
	self.released = false;
	arm();    // so the other interpreters park too

	lock.unlock();
	m_on_stop(stop);
	lock.lock();
	serve(self, lock);
}

void LuaDebugger::waitForOthers(Vm& vm, lua_State* state) {
	Parked self(vm, state);
	std::unique_lock lock(m_mutex);
	while (m_stopped) {
		serve(self, lock);
	}
}

void LuaDebugger::serve(Parked& parked, std::unique_lock<std::mutex>& lock) {
	if (m_stopped && !m_parked.contains(parked.thread)) {
		m_parked[parked.thread] = &parked;
		parked.released = false;
	}
	while (true) {
		m_changed.wait(lock, [&] { return parked.released || !parked.jobs.empty(); });
		if (parked.released) {
			parked.jobs.clear();    // whoever asked gets "resumed" as an answer
			return;
		}
		auto job = std::move(parked.jobs.front());
		parked.jobs.pop_front();
		lock.unlock();
		{
			const Flag evaluating(t_evaluating);
			job(parked);
			job = nullptr;
		}
		lock.lock();
	}
}

void LuaDebugger::release() {
	m_stopped = false;
	for (const auto& [thread, parked] : m_parked) {
		parked->released = true;
	}
	m_parked.clear();
	m_changed.notify_all();
}

void LuaDebugger::pause() {
	const std::scoped_lock lock(m_mutex);
	if (!m_stopped) {
		m_pause = true;
		arm();
	}
}

void LuaDebugger::resume(u64 thread, Step step) {
	const std::scoped_lock lock(m_mutex);
	if (!m_stopped) {
		return;
	}
	if (const auto found = m_parked.find(thread); found != m_parked.end() && step != Step::none) {
		const Parked& parked = *found->second;
		Vm& vm = parked.vm;
		// the engine called this function
		// nothing to step out to
		const bool outermost = parked.state == vm.main && parked.depth <= 1;
		vm.step = step;
		vm.announce = true;
		vm.step_state = parked.state;
		vm.step_depth = parked.depth;
		vm.stepping = step != Step::out || !outermost;
	}
	release();
	arm();
}

void LuaDebugger::resumeAll() {
	const std::scoped_lock lock(m_mutex);
	++m_generation;
	m_pause = false;
	for (const auto& [main, vm] : m_vms) {
		vm->stepping = false;
	}
	release();
	arm();
}

auto LuaDebugger::threads() -> std::vector<u64> {
	const std::scoped_lock lock(m_mutex);
	std::vector<u64> result;
	result.reserve(m_parked.size());
	for (const auto& [thread, parked] : m_parked) {
		result.push_back(thread);
	}
	return result;
}

auto LuaDebugger::stepInArmed(lua_State* state) -> bool {
	const Vm* vm = vmOf(state);
	return vm != nullptr && vm->stepping && vm->step == Step::in && vm->announce && !t_evaluating;
}

void LuaDebugger::armStepIn(lua_State* state) {
	Vm* vm = vmOf(state);
	if (vm == nullptr || t_evaluating) {
		return;
	}
	const std::scoped_lock lock(vm->owner->m_mutex);
	vm->step = Step::in;
	vm->announce = false;
	vm->stepping = true;
	vm->owner->arm();
}

void LuaDebugger::cancelStep(lua_State* state) {
	Vm* vm = vmOf(state);
	if (vm == nullptr) {
		return;
	}
	const std::scoped_lock lock(vm->owner->m_mutex);
	vm->stepping = false;
	vm->owner->arm();
}

auto LuaDebugger::callDepth(lua_State* state) -> int {
	lua_Debug info;
	int depth = 0;
	while (lua_getstack(state, depth, &info) != 0) {
		++depth;
	}
	return depth;
}

auto LuaDebugger::currentThread() -> u64 {
#if defined(_WIN32)
	return GetCurrentThreadId();
#elif defined(__APPLE__)
	u64 id = 0;
	pthread_threadid_np(nullptr, &id);
	return id;
#else
	return static_cast<u64>(syscall(SYS_gettid));
#endif
}

void LuaDebugger::callers(
    lua_State* state, lua_State* until, int until_depth,
    const std::function<void(std::string_view source, std::string_view function, int line)>& add
) {
	const Vm* vm = vmOf(state);
	if (vm == nullptr) {
		return;
	}
	for (lua_State* each : vm->chain(state)) {
		const int depth = callDepth(each);
		lua_Debug info;
		for (int level = 0; (each != until || depth - level > until_depth) && lua_getstack(each, level, &info) != 0; ++level) {
			lua_getinfo(each, "Sl", &info);
			if (info.currentline >= 0) {
				add(sourceName(info), vm->owner->nameOf(each, info), info.currentline);
			}
		}
		if (each == until) {
			return;
		}
	}
}

auto LuaDebugger::nameOf(lua_State* state, const lua_Debug& frame) -> std::string {
	if (frame.linedefined <= 0) {
		return "main chunk";
	}
	if (std::string name = m_table.functionName(sourceName(frame), frame.linedefined); !name.empty()) {
		return name;
	}
	lua_Debug info = frame;
	lua_getinfo(state, "n", &info);
	return info.name != nullptr ? std::string(info.name) : std::format("function at line {}", info.linedefined);
}

auto LuaDebugger::setBreakpoints(std::string source, std::vector<Breakpoint> points) -> std::vector<Bound> {
	auto bound = m_table.setLines(std::move(source), std::move(points));
	const std::scoped_lock lock(m_mutex);
	arm();
	return bound;
}

auto LuaDebugger::setFunctionBreakpoints(std::vector<FunctionBreakpoint> points) -> std::vector<Bound> {
	auto bound = m_table.setFunctions(std::move(points));
	const std::scoped_lock lock(m_mutex);
	arm();
	return bound;
}

void LuaDebugger::clearBreakpoints() {
	m_table.clear();
	const std::scoped_lock lock(m_mutex);
	arm();
}

auto LuaDebugger::rebind(std::string_view source) -> std::vector<Bound> {
	auto bound = m_table.rebind(source);
	const std::scoped_lock lock(m_mutex);
	arm();
	return bound;
}

template<typename F>
auto LuaDebugger::ask(u64 thread, F question) {
	using Answer = std::invoke_result_t<F, Parked&>;
	auto task = std::make_shared<std::packaged_task<Answer(Parked&)>>(std::move(question));
	auto answer = task->get_future();
	{
		const std::scoped_lock lock(m_mutex);
		const auto found = m_parked.find(thread);
		if (found == m_parked.end()) {
			throw std::runtime_error("The thread is running");
		}
		found->second->jobs.emplace_back([task = std::move(task)](Parked& parked) { (*task)(parked); });
		m_changed.notify_all();
	}
	if (answer.wait_for(k_answer_timeout) != std::future_status::ready) {
		throw std::runtime_error("Lua didn't answer in time");
	}
	try {
		return answer.get();
	} catch (const std::future_error&) { throw std::runtime_error("The thread is running"); }
}

auto LuaDebugger::stack(u64 thread) -> std::vector<Frame> {
	return ask(thread, [this](Parked& parked) {
		std::vector<Frame> result;
		result.reserve(parked.frames.size());
		for (const FrameRef& frame : parked.frames) {
			result.push_back({
			  .level = static_cast<int>(result.size()),
			  .source = std::string(sourceName(frame.info)),
			  .function = nameOf(frame.state, frame.info),
			  .line = frame.info.currentline,
			});
		}
		return result;
	});
}

auto LuaDebugger::scopes(u64 thread, int level) -> std::vector<Variable> {
	return ask(thread, [level](Parked& parked) {
		const FrameRef& frame = parked.frame(level);
		std::vector<Variable> result(1);
		result[0].name = "Locals";
		result[0].reference = parked.remember({.kind = Reference::Kind::locals, .level = level});
		if (parked.hasUpvalues(frame)) {
			result.emplace_back().name = "Upvalues";
			result.back().reference = parked.remember({.kind = Reference::Kind::upvalues, .level = level});
		}
		if (pushLocal(parked.state, frame, "self")) {
			if (Variable self = parked.pop("self", "self"); self.reference != 0) {
				result.push_back(std::move(self));
			}
		}
		return result;
	});
}

auto LuaDebugger::expand(u64 thread, int reference) -> std::vector<Variable> {
	return ask(thread, [reference](Parked& parked) {
		const Reference target = parked.reference(reference);
		return target.kind == Reference::Kind::value ? parked.fields(target) : parked.variables(target);
	});
}

auto LuaDebugger::evaluate(u64 thread, int level, std::string_view expression) -> Variable {
	return ask(thread, [level, expression = std::string(expression)](Parked& parked) {
		if (!run(parked.state, parked.frame(level), expression)) {
			return popError(parked.state);
		}
		return parked.pop(expression, expression);
	});
}

auto LuaDebugger::assign(u64 thread, int reference, std::string_view name, std::string_view expression) -> Variable {
	return ask(thread, [reference, name = std::string(name), expression = std::string(expression)](Parked& parked) {
		lua_State* state = parked.state;
		const Reference target = parked.reference(reference);
		if (!run(state, parked.frame(target.level), expression)) {
			return popError(state);
		}
		if (target.kind != Reference::Kind::value) {
			lua_pushvalue(state, -1);
			if (!popInto(state, parked.frame(target.level), name.c_str())) {
				lua_pop(state, 1);
				throw std::runtime_error(std::format("There's no variable {}", name));
			}
			return parked.pop(name, name);
		}

		lua_pushcfunction(state, [](lua_State* l) -> int {
			lua_settable(l, 1);
			return 0;
		});
		lua_rawgeti(state, LUA_REGISTRYINDEX, target.registry);
		if (!pushKey(state, name)) {
			lua_pop(state, 3);
			throw std::runtime_error(std::format("{} can't be changed from here", name));
		}
		lua_pushvalue(state, -4);
		if (lua_pcall(state, 3, 0, 0) != LUA_OK) {
			Variable error = popError(state);
			lua_pop(state, 1);
			return error;
		}
		return parked.pop(name, fieldPath(target.path, name, true));
	});
}

}

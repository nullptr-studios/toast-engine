/**
 * @file script_lines.cpp
 * @ingroup api_scripting
 */

#include "script_lines.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <lua.hpp>
#include <memory>
#include <regex>
#include <set>
#include <stdexcept>

static_assert(LUA_VERSION_NUM == 504, "DumpReader follows the Lua 5.4 lua_dump layout, check ldump.c before updating Lua");

namespace scripting::debug {

namespace _detail {

class DumpReader {
public:
	explicit DumpReader(std::string_view bytes) : m_bytes(bytes) { }

	auto read() -> std::vector<FunctionLines> {
		constexpr std::size_t k_header = 4 + 1 + 1 + 6 + 3 + sizeof(lua_Integer) + sizeof(lua_Number);
		skip(k_header + 1);    // and the main function's upvalue count
		function();
		return std::move(m_functions);
	}

private:
	void skip(std::size_t count) {
		if (count > m_bytes.size()) {
			throw std::runtime_error("truncated Lua dump");
		}
		m_bytes.remove_prefix(count);
	}

	auto byte() -> std::uint8_t {
		const char value = m_bytes.empty() ? '\0' : m_bytes.front();
		skip(1);
		return static_cast<std::uint8_t>(value);
	}

	auto size() -> std::size_t {
		std::size_t value = 0;
		std::uint8_t group = 0;
		do {
			group = byte();
			value = (value << 7) | (group & 0x7FU);
		} while ((group & 0x80U) == 0);
		return value;
	}

	void string() {
		if (const std::size_t length = size(); length > 0) {
			skip(length - 1);
		}
	}

	void constants() {
		for (std::size_t left = size(); left > 0; --left) {
			switch (byte()) {
				case 0x03: skip(sizeof(lua_Integer)); break;
				case 0x13: skip(sizeof(lua_Number)); break;
				case 0x04:
				case 0x14: string(); break;
				default: break;    // nil and booleans have no payload
			}
		}
	}

	void function() {
		const std::size_t index = m_functions.size();
		m_functions.emplace_back();
		string();
		const int first = static_cast<int>(size());
		(void)size();    // last line
		(void)byte();    // parameters
		const bool vararg = byte() != 0;
		(void)byte();    // stack size
		skip(size() * 4);
		constants();
		skip(size() * 3);
		for (std::size_t left = size(); left > 0; --left) {
			function();
		}

		const std::size_t count = size();
		const std::string_view deltas = m_bytes.substr(0, count);
		skip(count);
		std::vector<int> absolute(size());
		for (int& line : absolute) {
			(void)size();    // instruction
			line = static_cast<int>(size());
		}

		std::set<int> lines;
		int line = first;
		std::size_t next_absolute = 0;
		for (std::size_t pc = 0; pc < deltas.size(); ++pc) {
			constexpr signed char k_absolute = -0x80;
			const auto delta = static_cast<signed char>(deltas[pc]);
			line = delta == k_absolute ? absolute.at(next_absolute++) : line + delta;
			// a vararg function starts with a setup instruction that never fires a line event
			if (pc > 0 || !vararg) {
				lines.insert(line);
			}
		}

		for (std::size_t left = size(); left > 0; --left) {
			string();
			(void)size();
			(void)size();
		}
		for (std::size_t left = size(); left > 0; --left) {
			string();
		}

		m_functions[index].first = first;
		m_functions[index].lines.assign(lines.begin(), lines.end());
	}

	std::string_view m_bytes;
	std::vector<FunctionLines> m_functions;
};

/**
 * @brief Reads a function's name off the line that declares it
 * @param line  Source line
 * @return The last part of the name, or empty
 */
static auto declaredName(const std::string& line) -> std::string {
	static const std::regex named(R"(function\s+(?:[\w.]*[.:])?(\w+)\s*\()");
	static const std::regex assigned(R"((\w+)\s*=\s*function\b)");
	std::smatch match;
	if (std::regex_search(line, match, named) || std::regex_search(line, match, assigned)) {
		return match[1];
	}
	return {};
}

}

using namespace _detail;

auto functionLines(std::string_view source, std::string* error) -> std::vector<FunctionLines> {
	const std::unique_ptr<lua_State, decltype(&lua_close)> state(luaL_newstate(), &lua_close);
	if (luaL_loadbufferx(state.get(), source.data(), source.size(), "=script", "t") != LUA_OK) {
		if (error != nullptr) {
			*error = lua_tostring(state.get(), -1);
		}
		return {};
	}

	std::string bytes;
	const lua_Writer writer = [](lua_State*, const void* data, std::size_t length, void* out) -> int {
		static_cast<std::string*>(out)->append(static_cast<const char*>(data), length);
		return 0;
	};
	lua_dump(state.get(), writer, &bytes, 0);
	auto functions = DumpReader(bytes).read();

	std::vector<std::string> text;
	for (std::size_t at = 0; at <= source.size();) {
		const std::size_t end = std::min(source.find('\n', at), source.size());
		text.emplace_back(source.substr(at, end - at));
		at = end + 1;
	}
	for (FunctionLines& function : functions) {
		if (function.first > 0 && static_cast<std::size_t>(function.first) <= text.size()) {
			function.name = declaredName(text[static_cast<std::size_t>(function.first) - 1]);
		}
	}
	return functions;
}

auto bindLine(const std::vector<FunctionLines>& functions, int line) -> int {
	int best = 0;
	for (const FunctionLines& function : functions) {
		const auto found = std::ranges::lower_bound(function.lines, line);
		if (found != function.lines.end() && (best == 0 || *found < best)) {
			best = *found;
		}
	}
	return best;
}

}

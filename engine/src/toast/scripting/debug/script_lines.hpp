/**
 * @file script_lines.hpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief Which lines of a script have code so breakpoints can bind before the script runs
 *
 * Lua only reports the active lines of a function object, and nested functions don't exist until
 * their parent ran. Compiling the text and reading the line tables out of `lua_dump` gives every
 * function at once without touching a game interpreter.
 *
 * @ingroup api_scripting
 */

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace scripting::debug {

/// One function of a script
struct FunctionLines {
	std::string name;          ///< `tick` for `function M:tick()`; empty when it has no obvious name
	int first = 0;             ///< Line of the `function` keyword, 0 for the main chunk
	std::vector<int> lines;    ///< Lines a breakpoint can stop on, ascending
};

/**
 * @brief Compiles a script and lists its functions
 * @param source  Script text
 * @param error   Receives the syntax error, may be null
 * @return Main chunk first, then nested functions; empty on a syntax error
 */
auto functionLines(std::string_view source, std::string* error = nullptr) -> std::vector<FunctionLines>;

/**
 * @brief Finds where a breakpoint asked for at @p line really goes
 * @param functions  From functionLines()
 * @param line       Requested line
 * @return The first line with code at or after it, 0 if there's none
 */
auto bindLine(const std::vector<FunctionLines>& functions, int line) -> int;

}

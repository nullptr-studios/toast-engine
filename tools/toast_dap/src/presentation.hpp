/**
 * @file presentation.hpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief Turns what the debuggers say into what a person wants to read
 */

#pragma once

#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace toast_dap {

/// LLDB commands that make it write math types as numbers
auto valueFormats() -> const std::vector<std::string>&;

/**
 * @brief Shortens a C++ type: `std::string`, `glm::vec3`, containers without allocators
 * @param type  Type as LLDB writes it
 * @return The type as code has it
 */
auto tidyType(std::string type) -> std::string;

/**
 * @brief Shortens a function name from a PDB: no return type, `class` or `__cdecl`
 * @param name  Frame name as LLDB writes it
 * @return `pong::Ball::serve(int)`
 */
auto tidyFunction(std::string name) -> std::string;

/**
 * @brief Takes the addresses out of a C++ value
 * @param value  Text as LLDB writes it
 * @param type   Its type; only pointers and what contains them are changed
 * @return What it points at, `nullptr`, or the address without zeros if nothing else is known
 */
auto tidyValue(std::string value, std::string_view type) -> std::string;

auto isGenerated(std::string_view global) -> bool;

auto baseName(std::string_view name) -> std::string;

void hintKind(nlohmann::json& item);

/**
 * @brief Adapts a value to JetBrains IDEs, whose DAP client picks icons and colors by a few exact type names
 * @param item  A variable or an answer to `evaluate`
 * @param key   Which field has the text
 */
void forJetBrains(nlohmann::json& item, const std::string& key);

}

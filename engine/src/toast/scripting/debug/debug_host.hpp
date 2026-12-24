/**
 * @file debug_host.hpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief The engine's debug server
 * @ingroup api_scripting
 */

#pragma once

#include <string_view>

namespace scripting::debug {

void stopServer();

void tick();

/**
 * @brief Tells the debugger a script's text changed, before the new one runs
 * @param uri  Its asset URI
 */
void scriptReloaded(std::string_view uri);

}

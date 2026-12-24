/**
 * @file missing_types.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief Counts node types that prefabs asked for but no loaded module provides
 * @ingroup api_world
 *
 * Loading collects them from any thread; the engine takes the tally once per frame, logs one warning per type
 * naming the extension that would provide it, and sends `event::MissingNodeTypes` so the editor can offer to
 * install it.
 */

#pragma once

#include <map>
#include <string>
#include <string_view>
#include <toast/types.hpp>

namespace toast::world {

/**
 * @brief Counts one node that couldn't get its real type
 * @param type The reflected type name from the prefab
 * @threadsafe
 */
void recordMissingType(std::string_view type);

/**
 * @brief Returns the tally since the last call and resets it
 * @return Type name to node count, sorted by name
 * @threadsafe
 */
[[nodiscard]]
auto takeMissingTypes() -> std::map<std::string, u32>;

}

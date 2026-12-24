/**
 * @file node_command.hpp
 * @author Xein
 * @date 25 Nov 2026
 * @brief The `node` command
 * @ingroup api_console
 */

#pragma once

#include "model.hpp"

#include <functional>
#include <string_view>
#include <toast/types.hpp>

namespace toast::console {

/// Returns the root of the world the `node` command walks, or an empty Box when there's no world
using NodeRoot = std::function<Box<Node>()>;

/**
 * @brief Completes a `node` or `show` argument: node names, members, then values
 * @param root    World root getter
 * @param line    The whole input line
 * @param cursor  Cursor offset
 * @param base    Offset just past the command word
 * @return Suggestions; empty if there's no world
 */
[[nodiscard]]
auto completeNode(const NodeRoot& root, std::string_view line, usize cursor, usize base) -> Completion;

/**
 * @brief Runs a `node` command: describe a node, print or set a variable, or call a function
 *
 * The arguments are a node path, optionally a dot and a member name, then
 * a value for variables or `;`-separated arguments for functions.
 *
 * Looks up and parses now, applies later: any change or call is queued and
 * runs in runQueuedNodeWork() on the next frame. The returned message
 * echoes what was asked, not the result, so `called player.jump()` means
 * the call was queued.
 *
 * @param root       World root getter
 * @param arguments  Everything after `node`
 * @return What to log
 */
auto executeNode(const NodeRoot& root, std::string_view arguments) -> Result;

/**
 * @brief Reads a node variable for a pin, given as a node path, a dot and the variable name
 * @param root  World root getter
 * @param spec  The pin spec, e.g. `player/camera.fov`
 * @return A line like `player/camera.fov = 70`, or an error (functions can't be pinned)
 */
[[nodiscard]]
auto describeNode(const NodeRoot& root, std::string_view spec) -> Result;

/**
 * @brief Runs the node changes and calls queued by executeNode(), called through Model::applyQueued()
 * @mainthread
 */
void runQueuedNodeWork();

/// Completes an asset URI of one type, a folder at a time, adding quotes when the path has spaces (documented in
/// node_command.cpp)
[[nodiscard]]
auto completePath(std::string_view written, usize begin, std::string_view asset_type) -> Completion;

}

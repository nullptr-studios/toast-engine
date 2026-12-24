/**
 * @file commands.hpp
 * @author Xein
 * @date 18 Dec 2026
 * @brief Console commands that extensions add themselves
 * @ingroup api_console
 */

#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/settings/console/model.hpp>
#include <vector>

namespace toast::console {

/**
 * @brief A console command an extension adds, next to the built-in `set`, `node`, `show` and friends
 *
 * `run` gets everything after the command name, trimmed. It runs on the main thread, between frames,
 * so it may touch the world and other main-thread state. Return `{false, "..."}` for errors; the
 * message is shown in red.
 *
 * `complete` is optional. It gets the arguments typed so far (up to the cursor) and returns the
 * suggestions for the word being typed; an accepted suggestion replaces that last word. Without it the
 * console offers nothing past the command name.
 *
 * @code
 * toast::console::addCommand({
 *     .name = "spawn",
 *     .usage = "spawn <prefab uri> [count]",
 *     .description = "Instances a prefab under the world root",
 *     .run = [](std::string_view args) -> toast::console::Result {
 *         if (args.empty()) {
 *             return {false, "usage: spawn <prefab uri> [count]"};
 *         }
 *         // ...
 *         return {true, "spawned"};
 *     },
 * });
 * @endcode
 */
struct Command {
	std::string name;           ///< The first word, lowercase letters, digits, `_` and `.`
	std::string usage;          ///< Shown in the completion popup and in error messages, e.g. `spawn <prefab> [count]`
	std::string description;    ///< One line, shown next to the name while completing
	std::function<Result(std::string_view arguments)> run;                 ///< Runs the command, required
	std::function<std::vector<Entry>(std::string_view typed)> complete;    ///< Suggestions for the last word of @p typed, optional
};

/**
 * @brief Adds a console command, owned by the module that calls it
 *
 * The command goes away by itself when that module unloads, so an extension usually calls this from
 * `init()` and never removes it. Adding a name that's already taken by another extension replaces
 * it (with a warning). The built-in names (`set`, `node`, `show`, `pin`, `hide`, `unpin`, `restore`,
 * `reload`) can't be taken.
 *
 * @param command  The command; `name` and `run` are required
 * @return False if the name is empty, invalid or built in, or `run` is missing
 */
TOAST_API auto addCommand(Command command) -> bool;

/**
 * @brief Removes a command added with addCommand()
 * @param name  Command name
 */
TOAST_API void removeCommand(std::string_view name);

/**
 * @brief Lists the added commands, sorted by name
 * @return Copies of every command
 */
[[nodiscard]]
TOAST_API auto commands() -> std::vector<Command>;

/**
 * @brief Finds an added command
 * @param name  Command name, exact
 * @return A copy of the command, or an empty Command (no `run`) when there's none
 */
[[nodiscard]]
TOAST_API auto findCommand(std::string_view name) -> Command;

}

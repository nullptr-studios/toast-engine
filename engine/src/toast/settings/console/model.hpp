/**
 * @file model.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief Console commands, their completion and what they do
 * @ingroup api_console
 */

#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/types.hpp>
#include <toast/world/box.hpp>
#include <utility>
#include <vector>

namespace toast {
class Node;
}

namespace toast::console {

/// What a completion entry stands for, renderers can color or decorate by kind
enum class EntryKind : u8 {
	group,       ///< A param group, e.g. `time`
	subgroup,    ///< A dotted level inside a group, e.g. `hot_reload` in `assets`
	variable,    ///< A param, or a render pass under `renderer.pass`
	value,       ///< A value to type: `true`, `false`, an option name, an asset file
	command,     ///< A command name
	node,        ///< A node in the world tree, or a URI scheme or folder when completing asset paths
	field,       ///< A variable of a node: reflected field, `enabled`, or Lua script variable
	function     ///< A callable of a node: reflected method or Lua script function
};

/// One completion suggestion
struct Entry {
	std::string label;                       ///< Shown in the popup
	std::string insert;                      ///< Text that replaces the completed range when accepted
	std::string value;                       ///< Right-aligned detail: current value, type, or parameter list
	EntryKind kind = EntryKind::variable;    ///< What it is
};

/// Suggestions for the word under the cursor
struct Completion {
	std::vector<Entry> entries;    ///< Ranked suggestions, best first within each kind
	usize replace_begin = 0;       ///< Start of the byte range an accepted entry replaces
	usize replace_end = 0;         ///< End of that range

	std::string hint;    ///< Shown grayed at the right of the input line: usually the current value of what you're setting
};

/// The outcome of a command, shown in the console log
struct Result {
	bool ok = true;         ///< False for errors
	std::string message;    ///< What to show, empty means the command line itself is logged
};

/**
 * @brief Hooks that let `set` list and toggle render passes under `renderer.pass`
 *
 * The engine has no renderer, so a renderer extension installs these with
 * Console::setPassControl() and clears them on unload. Pass names are
 * turned into slugs: lowercase, runs of other characters become one `_`.
 */
struct PassControl {
	std::function<std::vector<std::pair<std::string, bool>>()> list;    ///< Returns every pass's display name and whether it's on
	std::function<void(std::string_view name, bool enabled)> set;       ///< Turns one pass, by display name, on or off
};

// clang-format off
/**
 * @brief Parses and runs console lines, and completes them as you type
 *
 * Commands (the first word):
 *
 * | Command | Syntax | Does |
 * |---------|--------|------|
 * | `set` | `set <group>.<id> [value]` | Without a value, prints the param. With one, queues it for Layer::runtime (not saved). `~` forms work. |
 * | `set` | `set renderer.pass.<slug> [true\|false\|on\|off\|1\|0]` | Prints or toggles a render pass, if a renderer installed PassControl. `render.` works as a prefix too. |
 * | `node` | `node <path>` | Prints a node's type and child count. |
 * | `node` | `node <path>.<variable> [value]` | Prints or sets a reflected field, `enabled`, or a Lua script variable. |
 * | `node` | `node <path>.<function> [arg;arg;...]` | Calls a reflected method or Lua function, arguments separated by `;`. |
 * | `show`, `pin` | `show <group>.<id>` or `show <path>.<variable>` | Keeps the value on screen, refreshed every 100 ms. |
 * | `hide`, `unpin` | `hide [spec \| all \| *]` | Without an argument lists what's shown; otherwise removes one pin or all. |
 * | `restore` | `restore` | Drops every runtime value and re-reads the config files (Registry::requestRestore()). |
 * | `reload` | `reload` | Reloads the root scene from its prefab. |
 *
 * Node paths are names separated by `/`, starting from the children of the
 * world root. `world` is the root itself, `global/<name>` finds a node by
 * name anywhere in the tree (it must be unique). Matching ignores case and
 * treats `_` as a space, so `Main Camera` is `main_camera`
 *
 * A line whose first word is a param path, like `time.scale 2`, is refused
 * with "did you mean 'set time.scale 2'?"
 *
 * Extensions add their own commands with addCommand() (commands.hpp). They
 * complete and run like the built-in ones and go away when the extension
 * unloads
 *
 * @see @ref manual_console
 */
// clang-format on

class TOAST_API Model {
public:
	/**
	 * @brief Suggests completions for the word under the cursor
	 * @param line    The input line
	 * @param cursor  Byte offset of the cursor
	 * @return Suggestions and the range they replace, empty when there's nothing to offer
	 * @mainthread Walks the world tree under a read lock, and lists assets
	 */
	[[nodiscard]]
	auto complete(std::string_view line, usize cursor) const -> Completion;

	/**
	 * @brief Runs one console line
	 *
	 * Param writes go through Registry::request() and node changes through a
	 * queue that applyQueued() drains, so nothing is changed during this call;
	 * both land at the start of the next frame.
	 *
	 * @param raw  The line
	 * @return What to log
	 */
	auto execute(std::string_view raw) -> Result;

	/// @brief Sets how node paths find the world root, and drops pins of node variables, which named the old tree
	/// @param root Returns the root; the engine passes World::root()
	void setNodeRoot(std::function<Box<Node>()> root);

	/**
	 * @brief Formats every pin as `label = value`
	 * @return One line per pin, in the order they were added
	 */
	[[nodiscard]]
	auto pinnedLines() const -> std::vector<std::string>;

	/// Runs node changes and calls queued by `node` commands, the engine calls it every frame, after Registry::applyPending()
	/// @mainthread
	static void applyQueued();

	/**
	 * @brief Sets the check `set` runs on asset values
	 * @param check  Returns false for a URI that doesn't resolve
	 */
	void setAssetCheck(std::function<bool(std::string_view)> check);

	/**
	 * @brief Installs or clears the render pass hooks
	 * @param control  Hooks from the renderer; empty to clear
	 */
	void setPassControl(PassControl control);

	/**
	 * @brief Sets what `reload` runs
	 * @param restart  Returns the message to log
	 */
	void setRestart(std::function<Result()> restart);

private:
	/**
	 * @brief Runs `set` on a render pass path, printing or toggling the pass
	 * @param path        The path as typed
	 * @param value_text  Value, or empty to print
	 * @return What to log
	 */
	auto executePass(std::string_view path, std::string_view value_text) -> Result;

	/// Something `show` keeps on screen
	struct Pin {
		std::string spec;          ///< What was typed: a param path or `<node path>.<variable>`
		bool parameter = false;    ///< True for a param, false for a node variable
	};

	/**
	 * @brief Runs `show`
	 * @param spec  Param path or node variable
	 * @return What to log
	 */
	auto pin(std::string_view spec) -> Result;

	/**
	 * @brief Runs `hide`
	 * @param spec  Pin to remove, `all`, `*`, or empty to list
	 * @return What to log
	 */
	auto hide(std::string_view spec) -> Result;
	/**
	 * @brief Completes the argument of `hide` from the current pins
	 * @param line    Input line
	 * @param cursor  Cursor offset
	 * @param base    Offset where the argument starts looking
	 * @return Suggestions
	 */
	[[nodiscard]]
	auto completeHide(std::string_view line, size_t cursor, size_t base) const -> Completion;

	/**
	 * @brief Reads a pin's current label and value
	 * @param pin  The pin
	 * @return Label and value text; the value is `(<error>)` when it can't be read
	 */
	[[nodiscard]]
	auto describe(const Pin& pin) const -> std::pair<std::string, std::string>;

	std::function<bool(std::string_view)> m_asset_check;    ///< From setAssetCheck()
	std::function<Box<Node>()> m_node_root;                 ///< From setNodeRoot()
	PassControl m_passes;                                   ///< From setPassControl()
	std::function<Result()> m_restart;                      ///< From setRestart()
	std::vector<Pin> m_pins;                                ///< Current pins
};

}

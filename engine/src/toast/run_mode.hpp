/**
 * @file run_mode.hpp
 * @author Xein
 * @date 28 Nov 2026
 * @brief Which host started the engine: the editor, a dev player or a shipped game
 * @ingroup api_core
 */

#pragma once

#include <toast/export.hpp>
#include <toast/types.hpp>

namespace toast {

/**
 * @brief How the engine was launched
 *
 * The host sets it through `toast_set_run_mode()` before `toast_init()`. The
 * player picks `packed` when the project folder has a `game.db`, `editor`
 * when started with `--editor-mode`, and `dev` otherwise. The default, if the
 * host never calls it, is `editor`.
 */
enum class RunMode : u8 {
	editor,    ///< Inside Toast Editor, `toast_set_run_mode(0)`
	dev,       ///< The player running an unpacked project from source, `toast_set_run_mode(1)`
	packed,    ///< A packaged, shipped game reading pak files, `toast_set_run_mode(2)`
};

/**
 * @brief What a node's tree is doing right now: being edited, or running as a game
 *
 * RunMode is per process; this is per tree. Inside the editor both exist at
 * once: the level you're editing is in `editor` while its play copy, in the
 * same process, is in `play` or `simulate`. Outside the editor (the player,
 * a shipped game) every tree is in `play`.
 *
 * Ask a node with Node::playMode(), or from Lua with `self:playMode()`.
 */
enum class PlayMode : u8 {
	editor,      ///< An editor tab in edit mode: `load`, `init` and `begin` run, the gameplay ticks don't
	play,        ///< The game is running: Play in the editor, the player, a shipped game
	simulate,    ///< Simulate in the editor (Shift+F5): the game runs, but you keep the editor camera
};

/**
 * @brief Returns the current run mode
 * @return The mode the host set, or RunMode::editor if it never set one
 * @threadsafe
 */
TOAST_API auto runMode() -> RunMode;

/**
 * @brief Shorthand for `runMode() == RunMode::packed`
 *
 * Use it to hide cheats and debug UI in shipped builds
 *
 * @return True in a packed game
 * @threadsafe
 */
TOAST_API auto isPackedGame() -> bool;

/**
 * @brief Asks the engine to close at the end of this frame
 *
 * It sets the flag the host's loop polls with `toast_should_close()`. Nothing
 * shuts down here; the host still calls `toast_shutdown()`. In the editor the
 * editor decides what "close" means.
 *
 * @mainthread
 */
TOAST_API void requestQuit();

}

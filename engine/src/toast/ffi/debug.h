/**
 * @file debug.h
 * @author Xein
 * @date 24 Dec 2026
 * @brief C access to the Lua debug server
 *
 * @ingroup api_ffi
 * @see @ref arch_ffi
 */

#pragma once
#include "export.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Starts the debug server on localhost and writes its info file, call it after toast_init()
 *
 * Restarts it if it was running. Never starts in a packed game.
 *
 * @param info_path  File to write; removed on stop. In `<project>/.toast/cache` it's `debug.json` for the editor
 *                   and `debug-player.json` for the player, so both can have the project open
 * @return Port it listens on, 0 on failure
 */
TOAST_C_API int toast_debug_start(const char* info_path) NOEXCEPT;

/**
 * @brief toast_debug_start() for a packaged game, which has no project folder to write in
 *
 * Only for development packages: a shipped game must not call it, a debugger can run any code.
 *
 * @param info_path  File to write; removed on stop. toast-dap looks in the `toast/debug` folder of the user's
 *                   local application data
 * @param project    `id` of the project, written to the file so toast-dap can find the game
 * @return Port it listens on, 0 on failure
 */
TOAST_C_API int toast_debug_start_game(const char* info_path, const char* project) NOEXCEPT;

/// Resumes scripts, drops the client and stops the server; toast_shutdown() does it too
TOAST_C_API void toast_debug_stop(void) NOEXCEPT;

/// @return 0 no debugger, 1 connected, 2 connected and done sending breakpoints
TOAST_C_API int toast_debug_client_state(void) NOEXCEPT;

/// @return 1 while a script is stopped in the debugger, 0 otherwise
TOAST_C_API int toast_debug_is_stopped(void) NOEXCEPT;

/**
 * @brief Resumes every script and ignores breakpoints until the next toast_debug_set_playing()
 *
 * Call it before ending play: a parked script holds the engine tick.
 */
TOAST_C_API void toast_debug_resume_all(void) NOEXCEPT;

/**
 * @brief Tells the debugger that a level started or stopped playing
 * @param playing  1 started, 0 stopped
 */
TOAST_C_API void toast_debug_set_playing(int playing) NOEXCEPT;

#ifdef __cplusplus
}
#endif

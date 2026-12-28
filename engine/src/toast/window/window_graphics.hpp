/**
 * @file window_graphics.hpp
 * @author Xein
 * @date 27 Dec 2026
 * @brief What Engine::createWindow() needs to know about the graphics API extensions asked for
 *
 * The public half (requestOpenGL() and friends) is in window.hpp.
 *
 * @ingroup api_window
 */

#pragma once

#include "window.hpp"

#include <toast/types.hpp>

struct SDL_Window;

namespace toast::window::graphics {

/**
 * @brief Starts SDL video under a window class name of our own
 *
 * An extension can bring its own copy of SDL (for gamepads, say). On Windows
 * both copies would register the class `SDL_app` for the same executable, and
 * whichever comes second fails.
 *
 * @return True if video is running, balance it with SDL_QuitSubSystem()
 */
auto initVideo() -> bool;

/**
 * @brief Gets SDL ready for a window of the requested kind
 * @return `SDL_WINDOW_VULKAN`, `SDL_WINDOW_OPENGL` or 0
 */
auto prepareWindow() -> u64;

/**
 * @brief Records what the window ended up as, which is a plain one if the requested kind couldn't be made
 * @param window  The new window
 */
void windowOpened(SDL_Window* window);

/// Forgets the window, called before it's destroyed
void windowClosed();

}

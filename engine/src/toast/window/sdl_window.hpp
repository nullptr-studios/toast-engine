/**
 * @file sdl_window.hpp
 * @author Xein & Dario
 * @date 7 May 2026
 * @brief The SDL3 game window and its translation of SDL events into engine events
 * @ingroup api_window
 */

#pragma once

#include "base_window.hpp"
#include "window_events.hpp"

#include <SDL3/SDL.h>
#include <glm/vec2.hpp>
#include <memory>
#include <toast/events/listener.hpp>
#include <toast/log.hpp>
#include <toast/types.hpp>

namespace toast {

/**
 * @brief The player's window, made by Engine::createWindow() (`toast_create_window`)
 *
 * pollEvents() turns SDL events into `event::Window*` events, all in pixel
 * units. It also handles a few things itself: F11 toggles fullscreen, Alt + F4
 * closes the window, the console gets text input while it's open, and `WindowMouseLock` switches to
 * relative mouse mode (unless the debug overlay owns the cursor).
 *
 * @mainthread
 * @see @ref manual_window
 */
class SDLWindow : public IBaseWindow {
public:
	/// HDR state as SDL reports it, mirrors toast::window::DisplayHdr
	struct DisplayHdr {
		bool enabled = false;    ///< HDR on
		f32 sdr_white = 1.0f;    ///< SDR white level
		f32 headroom = 1.0f;     ///< HDR headroom over SDR white
	};

	/**
	 * @brief Reads the HDR state of @p window
	 *
	 * A hidden window reports HDR off in SDL, so for hidden windows we ask
	 * the display instead. That way the renderer can pick an HDR swapchain
	 * before the window is shown.
	 *
	 * @param window  The SDL window
	 * @return The state
	 */
	static auto queryDisplayHdr(SDL_Window* window) -> DisplayHdr;

	/**
	 * @brief Starts SDL video and creates the window, asserts on failure
	 *
	 * Always adds RESIZABLE and HIGH_PIXEL_DENSITY to @p flags. If a VULKAN or
	 * OPENGL window can't be made it falls back to a plain one. Sends an
	 * initial `WindowDisplayScale`.
	 *
	 * @param title   Window title
	 * @param width   Width in window coordinates
	 * @param height  Height in window coordinates
	 * @param flags   Extra `SDL_WindowFlags`, such as VULKAN or HIDDEN
	 */
	SDLWindow(const char* title, unsigned width = 1080, unsigned height = 720, u64 flags = 0);

	/// Destroys the window
	~SDLWindow() override;

	/**
	 * @brief True after `ExitApplication` or a `WindowClose` for this window
	 * @return Whether to close
	 */
	[[nodiscard]]
	auto shouldClose() const -> bool override;

	/**
	 * @brief Returns the `SDL_Window*`
	 * @return The window
	 */
	[[nodiscard]]
	auto nativeHandle() const -> void* override;

	/// Drains the SDL event queue and sends engine events, see the class docs
	void pollEvents() override;

	/// Does nothing, the renderer presents
	void swapFramebuffers() override;

private:
	/**
	 * @brief Turns relative mouse mode on or off, keeping the reported cursor position continuous
	 * @param locked  Desired state
	 */
	void applyMouseLock(bool locked);

	/// Window state
	struct {
		// do not confuse SDL_Window with SDLWindow, they are not the same
		std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> sdl_window = {nullptr, SDL_DestroyWindow};    ///< The SDL window
		event::Listener event_listener;             ///< Subscriptions for close, lock and overlay events
		bool should_close = false;                  ///< Set by close events
		bool cursor_locked = false;                 ///< Relative mouse mode is on
		bool console_text_input = false;            ///< We started text input for the console (and must stop it)
		bool lock_requested = false;                ///< The game wants the mouse locked
		bool overlay_cursor = false;                ///< The debug overlay wants a free cursor; overrides the lock
		glm::vec2 virtual_mouse_position {0.0f};    ///< Pixel position built from relative motion while locked
	} m;                                          ///< The state
};

}

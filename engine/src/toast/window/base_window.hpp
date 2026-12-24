/**
 * @file base_window.hpp
 * @author Xein
 * @date 7 May 2026
 * @brief Interface the engine uses to talk to whatever owns the game window
 * @ingroup api_window
 */

#pragma once

#include <cstdint>
#include <toast/types.hpp>

namespace toast {

/// Which backend a window uses
enum class WindowType : u8 {
	sdl = 0,        ///< SDL3 window, used by the standalone player
	avalonia = 1    ///< Hosted inside the editor
};

/**
 * @brief A window the engine can poll
 * @mainthread
 */
class IBaseWindow {
public:
	IBaseWindow() = default;
	virtual ~IBaseWindow() = default;

	/**
	 * @brief Whether the user asked to close the window
	 * @return True after a close request
	 */
	[[nodiscard]]
	virtual auto shouldClose() const -> bool = 0;

	/**
	 * @brief Returns the backend's own window object
	 * @return An `SDL_Window*` for SDL
	 */
	[[nodiscard]]
	virtual auto nativeHandle() const -> void* = 0;

	/// Pumps OS events and turns them into engine events, called once a frame from Engine::tick
	virtual void pollEvents() = 0;
	/// Presents the frame, for backends that do it themselves, Vulkan presents in the renderer, so SDL does nothing here
	virtual void swapFramebuffers() = 0;

protected:
	WindowType type;    ///< The backend
};

}

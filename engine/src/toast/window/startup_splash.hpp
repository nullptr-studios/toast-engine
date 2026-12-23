/**
 * @file startup_splash.hpp
 * @author dario
 * @date 28 Oct 2026
 * @brief A small separate window that shows loading progress before the game window appears
 * @ingroup api_window
 */

#pragma once

#include <SDL3/SDL.h>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <toast/types.hpp>

namespace toast {

/**
 * @brief A 640x220 progress window drawn with SDL's software renderer and debug font
 *
 * Created lazily: nothing appears until work has been active for 250 ms, so
 * fast startups never flash a window. Shows the title with animated dots, a
 * progress bar (or a sweeping bar when the total is unknown), a count, and
 * up to three active items plus "+N more". Used by
 * toast::window::startupProgress() when no overlay is requested.
 *
 * @mainthread
 */
class StartupSplash {
public:
	/**
	 * @brief Prepares the splash, opens nothing yet
	 * @param flags  Extra SDL window flags for when it does open
	 */
	explicit StartupSplash(SDL_WindowFlags flags = 0) : m_flags(flags) { }

	/// Closes the window and releases SDL video if we started it
	~StartupSplash();

	StartupSplash(const StartupSplash&) = delete;
	auto operator=(const StartupSplash&) -> StartupSplash& = delete;

	/**
	 * @brief Opens the window if it's time, pumps its events and redraws, call it often while loading
	 * @param title     Headline
	 * @param finished  Items done
	 * @param total     Items in all; 0 for unknown
	 * @param active    Items in progress; while empty, the open timer is reset
	 */
	void update(std::string_view title, size_t finished, size_t total, std::span<const std::string> active);

	/**
	 * @brief Whether the user closed the splash (or the app got a quit request)
	 * @return True after a close
	 */
	[[nodiscard]]
	auto closeRequested() const -> bool {
		return m_close_requested;
	}

private:
	/**
	 * @brief Renders one frame, does nothing without a renderer
	 * @param title     Headline
	 * @param finished  Items done
	 * @param total     Items in all; 0 for unknown
	 * @param active    Items in progress
	 */
	void draw(std::string_view title, size_t finished, size_t total, std::span<const std::string> active) const;

	SDL_WindowFlags m_flags;               ///< Extra window flags
	SDL_Window* m_window = nullptr;        ///< The splash window, once open
	SDL_Renderer* m_renderer = nullptr;    ///< Software renderer; may be null if creation failed
	uint64_t m_first_active = 0;           ///< SDL ticks when work first became active, 0 when idle
	bool m_close_requested = false;        ///< Set by quit or close events
	bool m_video_ref = false;              ///< We hold a reference on SDL's video subsystem
};

}

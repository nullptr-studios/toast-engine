/**
 * @file startup_splash.hpp
 * @author dario
 * @date 28 Oct 2026
 */

#pragma once

#include <SDL3/SDL.h>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace toast {

/// Software drawn window shown while shaders and pipelines compile
class StartupSplash {
public:
	explicit StartupSplash(SDL_WindowFlags flags = 0) : m_flags(flags) { }

	~StartupSplash();

	StartupSplash(const StartupSplash&) = delete;
	auto operator=(const StartupSplash&) -> StartupSplash& = delete;

	/// Opens once @p active has stayed non empty for a moment so warm caches never flash it
	/// @param total 0 draws an indeterminate bar with @p finished as a count
	void update(std::string_view title, size_t finished, size_t total, std::span<const std::string> active);

	[[nodiscard]]
	auto closeRequested() const -> bool {
		return m_close_requested;
	}

private:
	void draw(std::string_view title, size_t finished, size_t total, std::span<const std::string> active) const;

	SDL_WindowFlags m_flags;
	SDL_Window* m_window = nullptr;
	SDL_Renderer* m_renderer = nullptr;
	/// SDL ticks when work was first seen, 0 before
	uint64_t m_first_active = 0;
	bool m_close_requested = false;
	bool m_video_ref = false;
};

}

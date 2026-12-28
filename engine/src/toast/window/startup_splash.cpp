/**
 * @file startup_splash.cpp
 * @ingroup api_window
 */

#include "startup_splash.hpp"

#include "window_icon.hpp"

namespace toast {

namespace _detail {

/// @todo This should prob be as settings
constexpr int k_width = 640;                 ///< Window width
constexpr int k_height = 220;                ///< Window height
constexpr float k_scale = 2.0f;              ///< Render scale, so the 8px debug font is readable
constexpr size_t k_listed_items = 3;         ///< Active items listed before "+N more"
constexpr uint64_t k_open_delay_ms = 250;    ///< Work must be active this long before the window opens
constexpr uint64_t k_dot_step_ms = 350;      ///< Time per step of the title's dot animation
constexpr uint64_t k_sweep_ms = 1400;        ///< Period of the indeterminate bar's sweep

}

using namespace _detail;

StartupSplash::~StartupSplash() {
	if (m_renderer != nullptr) {
		SDL_DestroyRenderer(m_renderer);
	}
	if (m_window != nullptr) {
		SDL_DestroyWindow(m_window);
	}
	if (m_video_ref) {
		SDL_QuitSubSystem(SDL_INIT_VIDEO);
	}
}

void StartupSplash::update(std::string_view title, size_t finished, size_t total, std::span<const std::string> active) {
	// Lazy open
	// The delay timer starts at the first update with active work and resets whenever the work list
	// goes empty, so short bursts never open a window
	// We take our own reference on SDL video (the game window may not exist yet) and release it in the destructor
	// If the renderer fails we keep the window and just skip drawing
	if (m_window == nullptr) {
		if (active.empty()) {
			m_first_active = 0;
			return;
		}
		const uint64_t now = SDL_GetTicks();
		if (m_first_active == 0) {
			m_first_active = now;
		}
		if (now - m_first_active < k_open_delay_ms) {
			return;
		}
		if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
			TOAST_WARN("SDLWindow", "Startup splash needs SDL video: {}", SDL_GetError());
			return;
		}
		m_video_ref = true;
		m_window = SDL_CreateWindow("Toast Engine", k_width, k_height, m_flags);
		if (m_window == nullptr) {
			TOAST_WARN("SDLWindow", "Startup splash window failed: {}", SDL_GetError());
			return;
		}
		setWindowIcon(m_window);
		m_renderer = SDL_CreateRenderer(m_window, "software");
		if (m_renderer == nullptr) {
			TOAST_WARN("SDLWindow", "Startup splash renderer failed: {}", SDL_GetError());
		}
	}

	for (SDL_Event event; SDL_PollEvent(&event);) {
		if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
			m_close_requested = true;
		}
	}

	draw(title, finished, total, active);
}

void StartupSplash::draw(std::string_view title, size_t finished, size_t total, std::span<const std::string> active) const {
	if (m_renderer == nullptr) {
		return;
	}

	const uint64_t now = SDL_GetTicks();
	SDL_SetRenderScale(m_renderer, k_scale, k_scale);
	SDL_SetRenderDrawColor(m_renderer, 22, 22, 26, 255);
	SDL_RenderClear(m_renderer);

	// Layout is in logical units (half the pixel size because of k_scale)
	// - heading at y17
	// - bar at y48
	// - count at y64
	// - item list from y80 down
	// The heading pads the dots with spaces so its width doesn't jitter
	constexpr f32 margin = 16.0f;
	constexpr f32 logical_width = static_cast<f32>(k_width) / k_scale;

	const size_t dots = (now / k_dot_step_ms) % 4;
	const std::string heading = std::format("{}{}{}", title, std::string(dots, '.'), std::string(3 - dots, ' '));
	SDL_SetRenderDrawColor(m_renderer, 160, 160, 170, 255);
	SDL_RenderDebugText(m_renderer, margin, 17.0f, heading.c_str());

	const SDL_FRect track {margin, 48.0f, logical_width - (2.0f * margin), 10.0f};
	SDL_SetRenderDrawColor(m_renderer, 48, 48, 56, 255);
	SDL_RenderFillRect(m_renderer, &track);
	SDL_SetRenderDrawColor(m_renderer, 255, 176, 64, 255);
	if (total > 0) {
		const float fraction = std::clamp(static_cast<float>(finished) / static_cast<float>(total), 0.0f, 1.0f);
		const SDL_FRect fill {track.x, track.y, track.w * fraction, track.h};
		SDL_RenderFillRect(m_renderer, &fill);
	} else {
		// Unknown total
		// a quarter-width block slides from fully off the left to fully off the right, clipped to the track
		const float block = track.w * 0.25f;
		const float phase = static_cast<float>(now % k_sweep_ms) / static_cast<float>(k_sweep_ms);
		const float left = track.x - block + ((track.w + block) * phase);
		const float clipped_left = std::max(left, track.x);
		const float clipped_right = std::min(left + block, track.x + track.w);
		const SDL_FRect fill {clipped_left, track.y, std::max(clipped_right - clipped_left, 0.0f), track.h};
		SDL_RenderFillRect(m_renderer, &fill);
	}

	SDL_SetRenderDrawColor(m_renderer, 240, 240, 240, 255);
	const std::string count = total > 0 ? std::format("{} / {}", finished, total) : std::format("{} built", finished);
	SDL_RenderDebugText(m_renderer, margin, 64.0f, count.c_str());

	SDL_SetRenderDrawColor(m_renderer, 160, 160, 170, 255);
	float y = 80.0f;
	for (size_t i = 0; i < std::min(active.size(), k_listed_items); ++i) {
		SDL_RenderDebugText(m_renderer, margin, y, active[i].c_str());
		y += 10.0f;
	}
	if (active.size() > k_listed_items) {
		SDL_RenderDebugText(m_renderer, margin, y, std::format("+{} more", active.size() - k_listed_items).c_str());
	}

	SDL_RenderPresent(m_renderer);
}

}

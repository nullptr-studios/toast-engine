#include "startup_splash.hpp"

namespace toast {

namespace {

constexpr int k_width = 640;
constexpr int k_height = 220;
/// SDL_RenderDebugText glyphs are 8 pixels
constexpr float k_scale = 2.0f;
constexpr size_t k_listed_items = 3;
/// Work shorter than this never opens the window
constexpr uint64_t k_open_delay_ms = 250;
/// One more dot each step, up to three, then back to none
constexpr uint64_t k_dot_step_ms = 350;
/// One sweep of the indeterminate bar
constexpr uint64_t k_sweep_ms = 1400;

}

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

	constexpr float margin = 16.0f;
	constexpr float logical_width = static_cast<float>(k_width) / k_scale;

	// Padded to three so the title does not shift as the dots cycle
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
		// The count is unknown ahead, a block sweeping the track shows it is still going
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

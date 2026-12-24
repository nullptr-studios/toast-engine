/**
 * @file window.hpp
 * @brief GlWindow, the renderer's own SDL window with an OpenGL context.
 *
 * The engine's window is created for Vulkan (`SDL_WINDOW_VULKAN`) by the copy
 * of SDL linked inside toast_engine, and SDL refuses a GL context on a window
 * that wasn't created with `SDL_WINDOW_OPENGL`. So the renderer opens its own
 * window with its own copy of SDL, keeps the engine's window hidden, and
 * forwards its input to the engine as the usual window events.
 */

#pragma once

#include <glm/vec2.hpp>
#include <optional>
#include <toast/types.hpp>

struct SDL_Window;
struct SDL_GLContextState;

namespace glr {

class GlWindow {
public:
	GlWindow() = default;
	~GlWindow();

	GlWindow(const GlWindow&) = delete;
	auto operator=(const GlWindow&) -> GlWindow& = delete;

	/**
	 * @brief Opens the window and makes a 3.3 core context current on the calling thread.
	 * @param title   Window title.
	 * @param width   Width in pixels.
	 * @param height  Height in pixels.
	 * @return False (with an error logged) if SDL, the window or the context failed.
	 */
	auto open(const char* title, u32 width, u32 height) -> bool;

	/// Destroys the context and the window. Safe to call twice.
	void close();

	/**
	 * @brief Drains SDL's queue and sends each event into the engine as a toast window event.
	 *
	 * Call it once per frame on the thread that opened the window.
	 */
	void pumpEvents();

	/// Shows the back buffer; blocks for vsync when it's on.
	void present();

	/**
	 * @brief Turns vsync on or off.
	 * @param on  True to wait for the display.
	 */
	void setVsync(bool on);

	/// Drawable size in pixels (can differ from the window size on high-DPI screens).
	[[nodiscard]]
	auto pixelSize() const -> glm::uvec2;

private:
	SDL_Window* m_window = nullptr;
	SDL_GLContextState* m_context = nullptr;
	/// Latest mouse position this batch, sent once at the end like the engine's window does.
	std::optional<glm::vec2> m_pending_mouse;
};

}

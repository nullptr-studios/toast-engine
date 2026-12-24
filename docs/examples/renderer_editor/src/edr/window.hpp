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
#include <thread>
#include <toast/types.hpp>

struct SDL_Window;
struct SDL_GLContextState;

namespace edr {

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
	 * @param hidden  Never show the window. In the editor we only need it for its GL context
	 *                and draw into an offscreen framebuffer instead.
	 * @return False (with an error logged) if SDL, the window or the context failed.
	 */
	auto open(const char* title, u32 width, u32 height, bool hidden = false) -> bool;

	/**
	 * @brief Opens a hidden 64 × 64 window on a thread of its own, for the editor.
	 *
	 * Windows lets only the thread that created a window destroy it, and the editor
	 * starts and stops extensions from more than one thread: its UI thread when a project
	 * opens or closes, its tick thread on a hot reload. A window owned by a thread that does
	 * nothing else can be closed from anywhere. The context comes back released: take it
	 * with makeCurrent() on the thread that draws.
	 *
	 * @param title  Window title (never shown, but it's what debuggers list).
	 * @return False (with an error logged) if SDL, the window or the context failed.
	 */
	auto openHidden(const char* title) -> bool;

	/// Destroys the context and the window, from any thread. Safe to call twice.
	void close();

	/**
	 * @brief Drains SDL's queue and sends each event into the engine as a toast window event.
	 *
	 * Call it once per frame on the thread that opened the window.
	 */
	void pumpEvents();

	/**
	 * @brief Makes the GL context current on the calling thread.
	 *
	 * A context is current on one thread at a time, and every gl call goes to the
	 * context current on the thread that makes it. The engine ticks us on one thread
	 * and may call destroy() from another, so we take the context before drawing,
	 * give it back after, and take it again before tearing down.
	 */
	void makeCurrent();

	/// Lets go of the GL context so another thread can take it.
	void releaseCurrent();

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
	/// close() for the thread that opened the window.
	void closeHere();

	SDL_Window* m_window = nullptr;
	SDL_GLContextState* m_context = nullptr;
	/// Latest mouse position this batch, sent once at the end like the engine's window does.
	std::optional<glm::vec2> m_pending_mouse;
	/// The thread that owns the window when openHidden() opened it.
	std::jthread m_owner;
};

}

/**
 * @file window.hpp
 * @brief NativeWindow, an SDL window whose HWND the DirectX 12 swapchain draws into.
 *
 * It's the OpenGL tutorial's GlWindow without the context: the engine's window
 * belongs to the engine's private copy of SDL, so we open our own, keep the
 * engine's hidden, and forward input as toast window events.
 */

#pragma once

#include <glm/vec2.hpp>
#include <optional>
#include <span>
#include <toast/types.hpp>

struct SDL_Window;

namespace dxr {

class NativeWindow {
public:
	NativeWindow() = default;
	~NativeWindow();

	NativeWindow(const NativeWindow&) = delete;
	auto operator=(const NativeWindow&) -> NativeWindow& = delete;

	/**
	 * @brief Opens the window.
	 * @param title   Window title.
	 * @param width   Width in pixels.
	 * @param height  Height in pixels.
	 * @return False (with an error logged) if SDL or the window failed.
	 */
	auto open(const char* title, u32 width, u32 height) -> bool;

	/// Destroys the window. Safe to call twice.
	void close();

	/// Drains SDL's queue and sends each event into the engine as a toast window event.
	void pumpEvents();

	/// The window's HWND, or null when it isn't open.
	[[nodiscard]]
	auto hwnd() const -> void*;

	/// Drawable size in pixels.
	[[nodiscard]]
	auto pixelSize() const -> glm::uvec2;

private:
	SDL_Window* m_window = nullptr;
	std::optional<glm::vec2> m_pending_mouse;
};

}

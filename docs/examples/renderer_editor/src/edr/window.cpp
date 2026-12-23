/**
 * @file window.cpp
 * @brief GlWindow: opening the window, the GL context, and forwarding input.
 */

#include "edr/window.hpp"

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <condition_variable>
#include <future>
#include <mutex>
#include <toast/events/event.hpp>
#include <toast/log.hpp>
#include <toast/window/window_events.hpp>

namespace edr {

GlWindow::~GlWindow() {
	close();
}

//! [window_open]
auto GlWindow::open(const char* title, u32 width, u32 height, bool hidden) -> bool {
#ifdef _WIN32
	// Both copies of SDL (the engine's and ours) would register the window class "SDL_app"
	// for the same executable, and the second registration fails. A name of our own avoids that.
	// The style is SDL's default: CS_BYTEALIGNCLIENT | CS_OWNDC, which GL needs.
	constexpr Uint32 cs_owndc = 0x0020;
	constexpr Uint32 cs_bytealignclient = 0x1000;
	SDL_RegisterApp("ToastGlEditorRenderer", cs_owndc | cs_bytealignclient, nullptr);
#endif
	if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
		TOAST_ERROR("OpenGL", "SDL video failed to start: {}", SDL_GetError());
		return false;
	}

	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
	SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
	SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);

	SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
	if (hidden) {
		flags |= SDL_WINDOW_HIDDEN;
	}
	m_window = SDL_CreateWindow(title, static_cast<int>(width), static_cast<int>(height), flags);
	if (m_window == nullptr) {
		TOAST_ERROR("OpenGL", "SDL_CreateWindow failed: {}", SDL_GetError());
		return false;
	}
	m_context = SDL_GL_CreateContext(m_window);
	if (m_context == nullptr) {
		TOAST_ERROR("OpenGL", "no OpenGL 3.3 core context: {}", SDL_GetError());
		closeHere();
		return false;
	}
	SDL_GL_MakeCurrent(m_window, m_context);
	if (!hidden) {
		// typed characters arrive as SDL_EVENT_TEXT_INPUT only while text input is on
		SDL_StartTextInput(m_window);
	}
	return true;
}

//! [window_open]

//! [open_hidden]
auto GlWindow::openHidden(const char* title) -> bool {
	std::promise<bool> opened;
	std::future<bool> result = opened.get_future();
	m_owner = std::jthread([this, title, &opened](const std::stop_token& stop) {
		const bool ok = open(title, 64, 64, true);
		if (ok) {
			SDL_GL_MakeCurrent(m_window, nullptr);    // the drawing thread takes it with makeCurrent()
		}
		opened.set_value(ok);
		if (!ok) {
			return;
		}
		// sleep until close() asks, then tear down on the thread that made the window
		std::mutex mutex;
		std::condition_variable_any wake;
		std::unique_lock lock(mutex);
		wake.wait(lock, stop, [] { return false; });
		closeHere();
	});
	if (!result.get()) {
		m_owner.join();
		return false;
	}
	return true;
}

void GlWindow::close() {
	if (m_owner.joinable()) {
		// let go of the context on this thread, then let the owner destroy it with the window
		if (m_context != nullptr) {
			SDL_GL_MakeCurrent(m_window, nullptr);
		}
		m_owner.request_stop();
		m_owner.join();
		return;
	}
	closeHere();
}

//! [open_hidden]

void GlWindow::closeHere() {
	if (m_context != nullptr) {
		SDL_GL_MakeCurrent(m_window, nullptr);
		SDL_GL_DestroyContext(m_context);
		m_context = nullptr;
	}
	if (m_window != nullptr) {
		SDL_DestroyWindow(m_window);
		m_window = nullptr;
		SDL_QuitSubSystem(SDL_INIT_VIDEO);
#ifdef _WIN32
		// balance open()'s SDL_RegisterApp; the class is removed when the count reaches zero, so a
		// hot-reloaded copy of the extension can register the same name again
		SDL_UnregisterApp();
#endif
	}
}

//! [window_pump]
void GlWindow::pumpEvents() {
	if (m_window == nullptr) {
		return;
	}
	const SDL_WindowID id = SDL_GetWindowID(m_window);
	const auto flush_mouse = [this] {
		if (m_pending_mouse) {
			event::send<event::WindowMousePosition>(m_pending_mouse->x, m_pending_mouse->y);
			m_pending_mouse.reset();
		}
	};

	for (SDL_Event e; SDL_PollEvent(&e);) {
		if (e.type != SDL_EVENT_QUIT && e.window.windowID != id) {
			continue;
		}
		if (e.type != SDL_EVENT_MOUSE_MOTION) {
			flush_mouse();
		}
		switch (e.type) {
			// the engine's own window checks WindowClose against its own id, so we ask to exit directly
			case SDL_EVENT_QUIT:
			case SDL_EVENT_WINDOW_CLOSE_REQUESTED: event::send<event::ExitApplication>(); break;

			case SDL_EVENT_KEY_DOWN:
			case SDL_EVENT_KEY_UP: {
				if (e.key.down && !e.key.repeat && e.key.key == SDLK_F11) {
					const bool fullscreen = (SDL_GetWindowFlags(m_window) & SDL_WINDOW_FULLSCREEN) != 0;
					SDL_SetWindowFullscreen(m_window, !fullscreen);
					break;
				}
				// same action codes as the engine: 0 released, 1 pressed, 2 repeated
				const int action = e.key.down ? (e.key.repeat ? 2 : 1) : 0;
				event::send<event::WindowKey>(
				    static_cast<int>(e.key.key), static_cast<int>(e.key.scancode), action, static_cast<int>(e.key.mod)
				);
				break;
			}

			case SDL_EVENT_TEXT_INPUT: {
				const char* text = e.text.text;
				usize length = SDL_strlen(text);
				while (length > 0) {
					event::send<event::WindowChar>(SDL_StepUTF8(&text, &length));
				}
				break;
			}

			// SDL reports the mouse in window coordinates, the engine in pixels
			case SDL_EVENT_MOUSE_MOTION: {
				const f32 density = SDL_GetWindowPixelDensity(m_window);
				m_pending_mouse = glm::vec2(e.motion.x, e.motion.y) * density;
				break;
			}

			case SDL_EVENT_MOUSE_BUTTON_DOWN:
			case SDL_EVENT_MOUSE_BUTTON_UP:
				event::send<event::WindowMouseButton>(
				    static_cast<int>(e.button.button), e.button.down ? 1 : 0, static_cast<int>(SDL_GetModState())
				);
				break;

			case SDL_EVENT_MOUSE_WHEEL: event::send<event::WindowMouseScroll>(e.wheel.x, e.wheel.y); break;

			case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: event::send<event::WindowResize>(e.window.data1, e.window.data2); break;

			case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
				event::send<event::WindowDisplayScale>(SDL_GetWindowDisplayScale(m_window));
				break;

			case SDL_EVENT_WINDOW_FOCUS_GAINED: event::send<event::WindowFocus>(true); break;
			case SDL_EVENT_WINDOW_FOCUS_LOST: event::send<event::WindowFocus>(false); break;

			default: break;
		}
	}
	flush_mouse();
}

//! [window_pump]

void GlWindow::makeCurrent() {
	if (m_context != nullptr) {
		SDL_GL_MakeCurrent(m_window, m_context);
	}
}

void GlWindow::releaseCurrent() {
	if (m_context != nullptr) {
		SDL_GL_MakeCurrent(m_window, nullptr);
	}
}

void GlWindow::present() {
	if (m_window != nullptr) {
		SDL_GL_SwapWindow(m_window);
	}
}

void GlWindow::setVsync(bool on) {
	SDL_GL_SetSwapInterval(on ? 1 : 0);
}

auto GlWindow::pixelSize() const -> glm::uvec2 {
	int width = 0;
	int height = 0;
	if (m_window != nullptr) {
		SDL_GetWindowSizeInPixels(m_window, &width, &height);
	}
	return {static_cast<u32>(width), static_cast<u32>(height)};
}

}

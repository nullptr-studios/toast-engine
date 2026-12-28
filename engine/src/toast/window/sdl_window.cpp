/**
 * @file sdl_window.cpp
 * @ingroup api_window
 */

#include "sdl_window.hpp"

#include "window_graphics.hpp"
#include "window_icon.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_video.h>
#include <SDL3/SDL_vulkan.h>
#include <toast/settings/console/console.hpp>

namespace _detail {

/**
 * @brief Decodes SDL's UTF-8 text input and sends one `WindowChar` per code point
 *
 * Invalid sequences (overlongs, surrogates, out of range, truncated) are
 * skipped one byte at a time with a warning, so a bad IME can't inject
 * garbage code points into text fields.
 *
 * @param text  UTF-8 from `SDL_EVENT_TEXT_INPUT`
 */
static void forwardUtf8(std::string_view text) {
	for (usize i = 0; i < text.size();) {
		const auto lead = static_cast<unsigned char>(text[i]);
		u32 codepoint = 0;
		usize length = 0;
		if (lead <= 0x7f) {
			codepoint = lead;
			length = 1;
		} else if (lead >= 0xc2 && lead <= 0xdf) {
			codepoint = lead & 0x1fu;
			length = 2;
		} else if (lead >= 0xe0 && lead <= 0xef) {
			codepoint = lead & 0x0fu;
			length = 3;
		} else if (lead >= 0xf0 && lead <= 0xf4) {
			codepoint = lead & 0x07u;
			length = 4;
		}

		bool valid = length > 0 && i + length <= text.size();
		for (usize j = 1; valid && j < length; j++) {
			const auto byte = static_cast<unsigned char>(text[i + j]);
			valid = (byte & 0xc0u) == 0x80u;
			codepoint = (codepoint << 6) | (byte & 0x3fu);
		}
		if (valid && length == 3) {
			const auto second = static_cast<unsigned char>(text[i + 1]);
			valid = !((lead == 0xe0 && second < 0xa0) || (lead == 0xed && second >= 0xa0));
		}
		if (valid && length == 4) {
			const auto second = static_cast<unsigned char>(text[i + 1]);
			valid = !((lead == 0xf0 && second < 0x90) || (lead == 0xf4 && second >= 0x90));
		}
		valid = valid && codepoint <= 0x10ffff && !(codepoint >= 0xd800 && codepoint <= 0xdfff);

		if (valid) {
			event::send<event::WindowChar>(codepoint);
			i += length;
		} else {
			TOAST_WARN("UI", "Discarding invalid UTF-8 byte in SDL text input");
			i++;
		}
	}
}

}

using namespace ::_detail;

namespace toast {

auto SDLWindow::queryDisplayHdr(SDL_Window* window) -> DisplayHdr {
	const SDL_PropertiesID props = SDL_GetWindowProperties(window);
	DisplayHdr hdr {
	  .enabled = SDL_GetBooleanProperty(props, SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN, false),
	  .sdr_white = SDL_GetFloatProperty(props, SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT, 1.0f),
	  .headroom = SDL_GetFloatProperty(props, SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT, 1.0f),
	};
	if ((SDL_GetWindowFlags(window) & SDL_WINDOW_HIDDEN) != 0) {
		if (const SDL_DisplayID display = SDL_GetDisplayForWindow(window); display != 0) {
			hdr.enabled = SDL_GetBooleanProperty(SDL_GetDisplayProperties(display), SDL_PROP_DISPLAY_HDR_ENABLED_BOOLEAN, false);
		}
	}
	return hdr;
}

SDLWindow::SDLWindow(const char* title, unsigned width, unsigned height, u64 flags) {
	ZoneScoped;
	const bool sdl_initialized = window::graphics::initVideo();
	TOAST_ASSERT(sdl_initialized, "Window", "SDL cannot be initialized");

	if ((flags & SDL_WINDOW_VULKAN) != 0) {
		const char* video_driver = SDL_GetCurrentVideoDriver();
		TOAST_INFO("SDLWindow", "SDL video driver: {}", video_driver ? video_driver : "(null)");
	}

	type = WindowType::sdl;

	// The effective lock is "game wants it and the overlay doesn't own the cursor", recomputed whenever either side changes
	// subscribe window to events
	m.event_listener.subscribe<event::ExitApplication>([this] { m.should_close = true; });
	m.event_listener.subscribe<event::WindowClose>([this](const event::WindowClose& e) {
		// check for the window ID first
		if (e.window_id == SDL_GetWindowID(m.sdl_window.get())) {
			m.should_close = true;
			return true;
		}

		return false;
	});
	m.event_listener.subscribe<event::WindowMouseLock>([this](const event::WindowMouseLock& e) {
		m.lock_requested = e.locked;
		applyMouseLock(m.lock_requested && !m.overlay_cursor);
		return false;
	});
	m.event_listener.subscribe<event::DebugOverlayCursor>([this](const event::DebugOverlayCursor& e) {
		m.overlay_cursor = e.owned;
		applyMouseLock(m.lock_requested && !m.overlay_cursor);
		return false;
	});

	m.sdl_window =
	    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)>(SDL_CreateWindow(title, width, height, flags), SDL_DestroyWindow);

	if (!m.sdl_window) {
		TOAST_ERROR("SDLWindow", "SDL_CreateWindow failed: {}", SDL_GetError());

		// usually a missing Vulkan or OpenGL driver
		// an empty window can at least be closed
		constexpr u64 graphics_flags = SDL_WINDOW_VULKAN | SDL_WINDOW_OPENGL;
		if ((flags & graphics_flags) != 0) {
			m.sdl_window.reset(SDL_CreateWindow(title, width, height, flags & ~graphics_flags));
		}
	}
	TOAST_ASSERT(m.sdl_window, "Window", "SDL Window couldn't be created: {}", SDL_GetError());
	window::graphics::windowOpened(m.sdl_window.get());
	setWindowIcon(m.sdl_window.get());

	event::send<event::WindowDisplayScale>(SDL_GetWindowDisplayScale(m.sdl_window.get()));
}

SDLWindow::~SDLWindow() {
	window::graphics::windowClosed();
}

auto SDLWindow::shouldClose() const -> bool {
	return m.should_close;
}

auto SDLWindow::nativeHandle() const -> void* {
	return m.sdl_window.get();
}

void SDLWindow::pollEvents() {
	ZoneScoped;

	// flush before other events so a click lands where the cursor was
	std::optional<glm::vec2> pending_mouse;
	const auto flush_mouse = [&pending_mouse] {
		if (pending_mouse) {
			event::send<event::WindowMousePosition>(pending_mouse->x, pending_mouse->y);
			pending_mouse.reset();
		}
	};

	// Text input follows the console
	// start it when the console opens (only if nobody else already started it, so we don't stop theirs later)
	// and stop it when the console closes
	{
		const bool console_open = toast::console::Console::get().isOpen();
		SDL_Window* window = m.sdl_window.get();
		if (console_open && !m.console_text_input) {
			m.console_text_input = !SDL_TextInputActive(window) && SDL_StartTextInput(window);
		} else if (!console_open && m.console_text_input) {
			m.console_text_input = false;
			SDL_StopTextInput(window);
		}
	}

	const SDL_WindowID window_id = SDL_GetWindowID(m.sdl_window.get());
	for (SDL_Event event; SDL_PollEvent(&event);) {
		ZoneScopedN("SDLWindow::event");

		// Only our window's events matter (reading windowID through the window member works for key and mouse events too,
		// since SDL puts it at the same offset)
		// Motion is coalesced
		// We keep the latest position and send it only when another event arrives or the loop ends,
		// so a 1000 Hz mouse costs one event per frame
		if (event.type != SDL_EVENT_QUIT && event.window.windowID != window_id) {
			continue;
		}
		if (event.type != SDL_EVENT_MOUSE_MOTION) {
			flush_mouse();
		}

		switch (event.type) {
			case SDL_EVENT_QUIT: {
				event::send<event::ExitApplication>();
				break;
			}

			case SDL_EVENT_WINDOW_CLOSE_REQUESTED: {
				event::send<event::WindowClose>(event.window.windowID);
				break;
			}

			case SDL_EVENT_KEY_DOWN:
			case SDL_EVENT_KEY_UP: {
				// hardcode f11 for fullscreen toggle
				if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat && event.key.key == SDLK_F11) {
					const bool fs = (SDL_GetWindowFlags(m.sdl_window.get()) & SDL_WINDOW_FULLSCREEN) != 0;
					SDL_SetWindowFullscreen(m.sdl_window.get(), !fs);
					break;
				}

				// hardcode alt f4 for closing the window
				if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F4 && (event.key.mod & SDL_KMOD_ALT) != 0) {
					if (!event.key.repeat) {
						event::send<event::WindowClose>(event.key.windowID);
					}
					break;
				}

				int action = 0;    // 0 = released, 1 = pressed, 2 = repeated
				if (event.key.down) {
					action = event.key.repeat ? 2 : 1;
				} else {
					action = 0;
				}
				event::send<event::WindowKey>(event.key.key, event.key.scancode, action, event.key.mod);
				break;
			}

			case SDL_EVENT_TEXT_INPUT: {
				if (event.text.text) {
					forwardUtf8(event.text.text);
				}
				break;
			}

			case SDL_EVENT_MOUSE_MOTION: {
				// mouse is in window coords but renderer and ui use pixels
				const f32 density = SDL_GetWindowPixelDensity(m.sdl_window.get());
				if (m.cursor_locked) {
					m.virtual_mouse_position += glm::vec2 {event.motion.xrel, event.motion.yrel} * density;
					pending_mouse = m.virtual_mouse_position;
				} else {
					pending_mouse = glm::vec2 {event.motion.x, event.motion.y} * density;
				}
				break;
			}

			case SDL_EVENT_MOUSE_BUTTON_DOWN:
			case SDL_EVENT_MOUSE_BUTTON_UP: {
				int action = event.button.down ? 1 : 0;
				int mods = SDL_GetModState();
				event::send<event::WindowMouseButton>(event.button.button, action, mods);
				break;
			}

			case SDL_EVENT_MOUSE_WHEEL: {
				event::send<event::WindowMouseScroll>(event.wheel.x, event.wheel.y);
				break;
			}

			case SDL_EVENT_DROP_FILE:
			case SDL_EVENT_DROP_TEXT: {
				// dropped filename
				std::vector<std::string> files;
				if (event.drop.data) {
					files.emplace_back(event.drop.data);
				}
				if (!files.empty()) {
					event::send<event::WindowDrop>(std::move(files));
				}
				break;
			}

			case SDL_EVENT_WINDOW_RESIZED: {
				// data1/data2 are window coordinates
				// the swapchain wants pixels
				int w = 0;
				int h = 0;
				SDL_GetWindowSizeInPixels(m.sdl_window.get(), &w, &h);
				event::send<event::WindowResize>(w, h);
				break;
			}

			case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED: {
				event::send<event::WindowDisplayScale>(SDL_GetWindowDisplayScale(m.sdl_window.get()));
				break;
			}

			case SDL_EVENT_WINDOW_HDR_STATE_CHANGED: {
				const DisplayHdr hdr = queryDisplayHdr(m.sdl_window.get());
				event::send<event::WindowHdr>(hdr.enabled, hdr.sdr_white, hdr.headroom);
				break;
			}

			case SDL_EVENT_WINDOW_FOCUS_GAINED: {
				event::send<event::WindowFocus>(true);
				break;
			}

			case SDL_EVENT_WINDOW_FOCUS_LOST: {
				event::send<event::WindowFocus>(false);
				break;
			}

			default: break;
		}
	}
	flush_mouse();
}

void SDLWindow::swapFramebuffers() {
	ZoneScoped;
}

void SDLWindow::applyMouseLock(bool locked) {
	if (m.cursor_locked == locked) {
		return;
	}

	// Locking
	// Start the virtual cursor at the real one, so the position stream doesn't jump
	//
	// Freeing
	// Warp the real cursor to where the virtual one ended up (clamped to the window,
	// converted back from pixels to window coordinates)
	m.cursor_locked = locked;
	SDL_SetWindowRelativeMouseMode(m.sdl_window.get(), locked);

	const f32 density = SDL_GetWindowPixelDensity(m.sdl_window.get());
	if (locked) {
		f32 x = 0.0f;
		f32 y = 0.0f;
		SDL_GetMouseState(&x, &y);
		m.virtual_mouse_position = glm::vec2 {x, y} * density;
		return;
	}

	// free the cursor where the game last saw it so position consumers do not see a jump
	int width = 0;
	int height = 0;
	SDL_GetWindowSize(m.sdl_window.get(), &width, &height);
	const glm::vec2 cursor = glm::clamp(
	    m.virtual_mouse_position / (density > 0.0f ? density : 1.0f),
	    glm::vec2 {0.0f},
	    glm::vec2 {static_cast<f32>(width), static_cast<f32>(height)}
	);
	SDL_WarpMouseInWindow(m.sdl_window.get(), cursor.x, cursor.y);
}

}

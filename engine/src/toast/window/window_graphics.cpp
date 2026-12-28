/**
 * @file window_graphics.cpp
 * @ingroup api_window
 */

#include "window_graphics.hpp"

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <condition_variable>
#include <future>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <toast/log.hpp>
#include <toast/module.hpp>
#include <toast/module_registry.hpp>
#include <unordered_map>
#include <vector>

namespace toast::window {

namespace _detail {

/// What an extension asked for before the window was made
struct Request {
	GraphicsApi api = GraphicsApi::vulkan;    ///< The API
	ModuleId module;                          ///< Who asked
	std::string name;                         ///< Its namespace, for the log
};

/// A context from createGlContext()
struct Context {
	SDL_Window* window = nullptr;    ///< The window it was made on
	ModuleId module;                 ///< Who made it
	std::jthread owner;              ///< Thread that owns the hidden window, not running for the game window
};

/// Everything this file remembers
struct State {
	std::mutex mutex;                                       ///< The editor makes and destroys contexts from more than one thread
	std::optional<Request> request;                         ///< The first request, if any
	OpenGlConfig config;                                    ///< For the window's format and for every context
	SDL_Window* window = nullptr;                           ///< The game window, null in the editor
	GraphicsApi window_api = GraphicsApi::vulkan;           ///< What the game window was made for
	std::unordered_map<SDL_GLContext, Context> contexts;    ///< Live contexts
};

/**
 * @brief Returns the state, leaked so no thread is joined while the DLL unloads
 * @return The state
 */
static auto state() -> State& {
	static State& s = [] -> State& {
		modules::onUnload("window graphics", 2, [](ModuleId id) {
			auto& st = state();
			std::vector<SDL_GLContext> leaked;
			{
				std::scoped_lock lock(st.mutex);
				// a reloaded extension asks again, and in the editor it may ask for something else
				if (st.request && st.request->module == id) {
					st.request.reset();
				}
				for (const auto& [handle, context] : st.contexts) {
					if (context.module == id) {
						leaked.push_back(handle);
					}
				}
			}
			for (SDL_GLContext handle : leaked) {
				TOAST_WARN("Window", "{} unloaded without destroying its OpenGL context", modules::namespaceOf(id));
				destroyGlContext(handle);
			}
		});
		return *new State;
	}();
	return s;
}

/**
 * @brief Returns the name of an API for the log
 * @param api  The API
 * @return Its name
 */
static auto apiName(GraphicsApi api) -> std::string_view {
	switch (api) {
		case GraphicsApi::vulkan: return "a Vulkan";
		case GraphicsApi::opengl: return "an OpenGL";
		case GraphicsApi::none: return "a plain";
	}
	return "an unknown";
}

/// Hands the config to SDL, which reads it for the next window and the next context
static void applyAttributes(const OpenGlConfig& config) {
	SDL_GL_ResetAttributes();
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, config.major);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, config.minor);
	SDL_GL_SetAttribute(
	    SDL_GL_CONTEXT_PROFILE_MASK, config.core ? SDL_GL_CONTEXT_PROFILE_CORE : SDL_GL_CONTEXT_PROFILE_COMPATIBILITY
	);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, config.debug ? SDL_GL_CONTEXT_DEBUG_FLAG : 0);
	SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
	SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, config.depth_bits);
	SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, config.stencil_bits);
	SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, config.samples > 1 ? 1 : 0);
	SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, config.samples > 1 ? config.samples : 0);
}

/**
 * @brief Records a request, or checks it against the window that's already there
 * @param api     The API
 * @param config  OpenGL options, null for the others
 * @return True if the caller gets that window
 */
static auto request(GraphicsApi api, const OpenGlConfig* config) -> bool {
	auto& s = state();
	const ModuleId module = currentModule();
	const std::string name = modules::namespaceOf(module);
	std::scoped_lock lock(s.mutex);

	if (s.window != nullptr && s.window_api != api) {
		TOAST_ERROR(
		    "Window",
		    "{} asked for {} window, but the game already has {} one. Restart the game to change it",
		    name,
		    apiName(api),
		    apiName(s.window_api)
		);
		return false;
	}
	if (s.request && s.request->api != api && s.request->module != module) {
		TOAST_ERROR(
		    "Window",
		    "{} asked for {} window, but {} asked for {} one first. Only one renderer can own the window",
		    name,
		    apiName(api),
		    s.request->name,
		    apiName(s.request->api)
		);
		return false;
	}
	if (!s.request || s.request->module == module) {
		s.request = Request {.api = api, .module = module, .name = name};
		if (config != nullptr) {
			s.config = *config;
		}
	}
	return true;
}

/**
 * @brief Makes a context on a hidden window, for hosts without a game window
 *
 * Windows lets only the thread that created a window destroy it, and the
 * editor loads and unloads extensions from more than one: its UI thread when
 * a project opens or closes, its tick thread on a hot reload. So the window
 * gets a thread that does nothing else, and can be closed from anywhere.
 *
 * @param config  The options
 * @param out     Receives the window and its thread
 * @return The context, current on no thread, or null
 */
static auto createHidden(const OpenGlConfig& config, Context& out) -> SDL_GLContext {
	std::promise<SDL_GLContext> opened;
	auto result = opened.get_future();
	out.owner = std::jthread([&config, &out, &opened](const std::stop_token& stop) {
		if (!graphics::initVideo()) {
			TOAST_ERROR("Window", "SDL video failed to start: {}", SDL_GetError());
			opened.set_value(nullptr);
			return;
		}
		applyAttributes(config);
		SDL_Window* window = SDL_CreateWindow("Toast Engine (hidden)", 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
		SDL_GLContext context = window != nullptr ? SDL_GL_CreateContext(window) : nullptr;
		if (context != nullptr) {
			SDL_GL_MakeCurrent(window, nullptr);
			out.window = window;
		} else {
			TOAST_ERROR("Window", "Couldn't create an OpenGL {}.{} context: {}", config.major, config.minor, SDL_GetError());
		}
		// `out` and `opened` belong to the caller and are gone once it has the result
		opened.set_value(context);

		if (context != nullptr) {
			std::mutex mutex;
			std::condition_variable_any wake;
			std::unique_lock lock(mutex);
			wake.wait(lock, stop, [] { return false; });
			SDL_GL_DestroyContext(context);
		}
		if (window != nullptr) {
			SDL_DestroyWindow(window);
		}
		SDL_QuitSubSystem(SDL_INIT_VIDEO);
	});
	return result.get();
}

}

using namespace _detail;

namespace graphics {

auto initVideo() -> bool {
#ifdef _WIN32
	// the style SDL uses by default, OpenGL needs CS_OWNDC
	static const bool registered = [] {
		constexpr Uint32 cs_owndc = 0x0020;
		constexpr Uint32 cs_bytealignclient = 0x1000;
		return SDL_RegisterApp("ToastEngine", cs_owndc | cs_bytealignclient, nullptr);
	}();
	if (!registered) {
		TOAST_WARN("Window", "Couldn't register the window class: {}", SDL_GetError());
	}
#endif
	// the window closes on alt f4 itself, on every platform
	SDL_SetHint(SDL_HINT_WINDOWS_CLOSE_ON_ALT_F4, "0");
	return SDL_InitSubSystem(SDL_INIT_VIDEO);
}

auto prepareWindow() -> u64 {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	switch (s.request ? s.request->api : GraphicsApi::vulkan) {
		case GraphicsApi::vulkan: return SDL_WINDOW_VULKAN;
		case GraphicsApi::opengl: applyAttributes(s.config); return SDL_WINDOW_OPENGL;
		case GraphicsApi::none: break;
	}
	return 0;
}

void windowOpened(SDL_Window* window) {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	const SDL_WindowFlags flags = SDL_GetWindowFlags(window);
	s.window = window;
	if ((flags & SDL_WINDOW_VULKAN) != 0) {
		s.window_api = GraphicsApi::vulkan;
	} else if ((flags & SDL_WINDOW_OPENGL) != 0) {
		s.window_api = GraphicsApi::opengl;
	} else {
		s.window_api = GraphicsApi::none;
	}
}

void windowClosed() {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	s.window = nullptr;
}

}

auto requestOpenGL(const OpenGlConfig& config) -> bool {
	return request(GraphicsApi::opengl, &config);
}

auto requestPlain() -> bool {
	return request(GraphicsApi::none, nullptr);
}

auto graphicsApi() -> GraphicsApi {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	if (s.window != nullptr) {
		return s.window_api;
	}
	return s.request ? s.request->api : GraphicsApi::vulkan;
}

auto createGlContext() -> void* {
	auto& s = state();
	OpenGlConfig config;
	SDL_Window* window = nullptr;
	{
		std::scoped_lock lock(s.mutex);
		config = s.config;
		window = s.window;
		if (window != nullptr && s.window_api != GraphicsApi::opengl) {
			TOAST_ERROR(
			    "Window", "The game has {} window, call requestOpenGL() in init() to get one for OpenGL", apiName(s.window_api)
			);
			return nullptr;
		}
	}

	Context context {.window = window, .module = currentModule()};
	SDL_GLContext handle = nullptr;
	if (window != nullptr) {
		applyAttributes(config);
		handle = SDL_GL_CreateContext(window);
		if (handle == nullptr) {
			TOAST_ERROR("Window", "Couldn't create an OpenGL {}.{} context: {}", config.major, config.minor, SDL_GetError());
		}
	} else {
		handle = createHidden(config, context);
	}
	if (handle == nullptr) {
		return nullptr;
	}

	SDL_GL_MakeCurrent(context.window, handle);
	std::scoped_lock lock(s.mutex);
	s.contexts.emplace(handle, std::move(context));
	return handle;
}

void destroyGlContext(void* context) {
	auto* handle = static_cast<SDL_GLContext>(context);
	auto& s = state();
	Context removed;
	{
		std::scoped_lock lock(s.mutex);
		const auto it = s.contexts.find(handle);
		if (it == s.contexts.end()) {
			return;
		}
		removed = std::move(it->second);
		s.contexts.erase(it);
	}
	// a context that's current somewhere can't be destroyed from another thread
	if (SDL_GL_GetCurrentContext() == handle) {
		SDL_GL_MakeCurrent(nullptr, nullptr);
	}
	if (removed.owner.joinable()) {
		removed.owner.request_stop();
		removed.owner.join();
	} else {
		SDL_GL_DestroyContext(handle);
	}
}

auto makeGlCurrent(void* context) -> bool {
	if (context == nullptr) {
		return SDL_GL_MakeCurrent(nullptr, nullptr);
	}
	auto* handle = static_cast<SDL_GLContext>(context);
	auto& s = state();
	SDL_Window* window = nullptr;
	{
		std::scoped_lock lock(s.mutex);
		const auto it = s.contexts.find(handle);
		if (it == s.contexts.end()) {
			return false;
		}
		window = it->second.window;
	}
	return SDL_GL_MakeCurrent(window, handle);
}

auto glProcAddress(const char* name) -> void* {
	return reinterpret_cast<void*>(SDL_GL_GetProcAddress(name));
}

void swapBuffers() {
	auto* window = static_cast<SDL_Window*>(native());
	if (window != nullptr && SDL_GL_GetCurrentWindow() == window) {
		SDL_GL_SwapWindow(window);
	}
}

auto setSwapInterval(i32 interval) -> bool {
	return SDL_GL_SetSwapInterval(interval);
}

auto nativeHandle() -> NativeHandle {
	auto* window = static_cast<SDL_Window*>(native());
	if (window == nullptr) {
		return {};
	}
	const SDL_PropertiesID props = SDL_GetWindowProperties(window);
	if (void* hwnd = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr)) {
		return {.system = WindowSystem::win32, .window = hwnd};
	}
	if (void* surface = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr)) {
		return {
		  .system = WindowSystem::wayland,
		  .window = surface,
		  .display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr)
		};
	}
	if (const Sint64 xid = SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0); xid != 0) {
		return {
		  .system = WindowSystem::x11,
		  .window = reinterpret_cast<void*>(static_cast<std::uintptr_t>(xid)),
		  .display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr)
		};
	}
	if (void* cocoa = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr)) {
		return {.system = WindowSystem::cocoa, .window = cocoa};
	}
	return {};
}

auto presentPixels(std::span<const u32> pixels, u32 width, u32 height) -> bool {
	auto* window = static_cast<SDL_Window*>(native());
	if (window == nullptr || width == 0 || height == 0 || pixels.size() < static_cast<usize>(width) * height) {
		return false;
	}
	if (graphicsApi() != GraphicsApi::none) {
		static bool told = false;
		if (!told) {
			told = true;
			TOAST_ERROR("Window", "presentPixels() needs a plain window, call requestPlain() in init()");
		}
		return false;
	}
	SDL_Surface* target = SDL_GetWindowSurface(window);
	if (target == nullptr) {
		return false;
	}
	// this wraps the caller's pixels without copying them, the blit converts to the window's format
	SDL_Surface* frame = SDL_CreateSurfaceFrom(
	    static_cast<int>(width),
	    static_cast<int>(height),
	    SDL_PIXELFORMAT_XRGB8888,
	    const_cast<u32*>(pixels.data()),
	    static_cast<int>(width * sizeof(u32))
	);
	if (frame == nullptr) {
		return false;
	}
	SDL_BlitSurface(frame, nullptr, target, nullptr);
	SDL_DestroySurface(frame);
	return SDL_UpdateWindowSurface(window);
}

}

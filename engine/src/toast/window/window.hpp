/**
 * @file window.hpp
 * @author Xein
 * @date 29 Nov 2026
 * @brief Window access for extensions
 *
 * All of these work on the window the engine made with toast_create_window()
 * (the player). In the editor there's no engine window: native() is null,
 * pixelSize() is 0x0, vulkanInstanceExtensions() is empty and
 * createVulkanSurface() returns 0, so a renderer has to handle that case.
 *
 * A window can only be used with the graphics API it was made for. The engine
 * makes a Vulkan one unless an extension asks for something else in its
 * init(), which runs before the window exists:
 *
 * @code
 * void init(toast::ExtensionContext&) override {
 *     toast::window::requestOpenGL({.major = 4, .minor = 1});
 * }
 *
 * void windowCreated(toast::ExtensionContext&) override {
 *     m_context = toast::window::createGlContext();
 * }
 * @endcode
 *
 * With Direct3D, Metal or a software renderer, call requestPlain() and use
 * nativeHandle() or presentPixels().
 *
 * Input arrives as events (see window_events.hpp), not through this API
 *
 * @ingroup api_window
 * @mainthread
 * @see @ref manual_window
 */

#pragma once
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/types.hpp>
#include <vector>

namespace toast::window {

/// Drawable size in physical pixels
struct PixelSize {
	u32 width = 0;     ///< Width in pixels
	u32 height = 0;    ///< Height in pixels
};

/**
 * @brief Returns the native window
 * @return The `SDL_Window*`, or null when there's no window
 */
TOAST_API auto native() -> void*;

/**
 * @brief Returns the drawable size in pixels, which is what the swapchain should use
 * @return The size; 0x0 with no window
 */
TOAST_API auto pixelSize() -> PixelSize;

/**
 * @brief Returns the display's content scale (1.0 at 96 DPI, 2.0 on most "retina" screens)
 * @return The scale; 1.0 with no window
 */
[[nodiscard]]
TOAST_API auto displayScale() -> f32;

/**
 * @brief Sets the mouse cursor by name
 * @param name  `move`, `pointer`, `resize`, `cross`, `text`, `wait`, `progress` or
 *              `unavailable`; anything else gives the default arrow
 */
TOAST_API void setCursor(std::string_view name);

/**
 * @brief Returns the clipboard's text
 * @return The text, or empty
 */
[[nodiscard]]
TOAST_API auto clipboardText() -> std::string;

/**
 * @brief Replaces the clipboard's text
 * @param text  New text
 */
TOAST_API void setClipboardText(std::string_view text);

/**
 * @brief Starts text input (IME composition, on-screen keyboards) with the candidate window near a caret
 * @param x            Caret x in pixels
 * @param y            Caret y in pixels
 * @param line_height  Caret height in pixels
 */
TOAST_API void startTextInput(i32 x, i32 y, i32 line_height);

/// Stops text input
TOAST_API void stopTextInput();

/**
 * @brief Keeps the window hidden after creation until show() is called
 *
 * Call it from an extension's windowCreated hook so the first visible frame
 * is a real one instead of a blank window
 */
TOAST_API void holdReveal();

/// Shows the window, cancels holdReveal()
TOAST_API void show();

/**
 * @brief Reports loading progress to the player's startup splash or overlay
 * @param title     Headline, such as "Compiling shaders"
 * @param finished  Items done
 * @param total     Items in all
 * @param active    Items in progress right now, shown as a short list
 * @param overlay   True to draw over the game window instead of in a separate splash
 */
TOAST_API void startupProgress(
    std::string_view title, usize finished, usize total, std::span<const std::string> active, bool overlay = false
);

/// Hides the splash or overlay started by startupProgress()
TOAST_API void endStartupProgress();

/// HDR state of the display the window is on
struct DisplayHdr {
	bool enabled = false;    ///< Whether the display is in HDR mode
	f32 sdr_white = 1.0F;    ///< Brightness of SDR white, in multiples of 80 nits
	f32 headroom = 1.0F;     ///< Brightest value the display can show, relative to SDR white
};

/**
 * @brief Returns the display's HDR state, changes also arrive as `event::WindowHdr`
 * @return The state; SDR defaults with no window
 */
[[nodiscard]]
TOAST_API auto displayHdr() -> DisplayHdr;

/// Graphics API a window is made for
enum class GraphicsApi : u8 {
	vulkan = 0,    ///< createVulkanSurface() works, the default
	opengl = 1,    ///< createGlContext() works, see requestOpenGL()
	none = 2       ///< Nothing set up, for nativeHandle() and presentPixels(), see requestPlain()
};

/// Options for requestOpenGL()
struct OpenGlConfig {
	i32 major = 3;           ///< Major version
	i32 minor = 3;           ///< Minor version
	bool core = true;        ///< Core profile; false asks for the compatibility profile
	bool debug = false;      ///< Debug context, so the driver reports errors through `GL_KHR_debug`
	i32 depth_bits = 24;     ///< Depth buffer bits
	i32 stencil_bits = 0;    ///< Stencil buffer bits
	i32 samples = 0;         ///< MSAA samples per pixel; 0 or 1 turns it off
};

/**
 * @brief Asks for a window that OpenGL can draw into
 *
 * Call it from your extension's init(). The first extension to ask decides,
 * and a different request from another one fails with an error in the log.
 * Asking again after a hot reload is fine as long as it's the same API.
 *
 * If the computer has no OpenGL driver the engine makes a plain window
 * instead, and createGlContext() returns null.
 *
 * @param config  Version, profile and buffer sizes
 * @return False if the window is, or will be, for another API
 */
TOAST_API auto requestOpenGL(const OpenGlConfig& config = {}) -> bool;

/**
 * @brief Asks for a window with no graphics API attached
 *
 * That's the one for Direct3D and Metal, which take a native handle, and for
 * renderers that make their pixels on the CPU. The rules are the same as for
 * requestOpenGL().
 *
 * @return False if the window is, or will be, for another API
 */
TOAST_API auto requestPlain() -> bool;

/**
 * @brief Returns the API the window was made for, or will be if it doesn't exist yet
 * @return The API
 */
[[nodiscard]]
TOAST_API auto graphicsApi() -> GraphicsApi;

/**
 * @brief Creates an OpenGL context and makes it current on the calling thread
 *
 * Call it from windowCreated(), after requestOpenGL() in init(). When there's
 * no window, as in the editor, the context is made on a hidden one. Draw into
 * a framebuffer object in that case.
 *
 * @return The context, or null with an error in the log
 */
[[nodiscard]]
TOAST_API auto createGlContext() -> void*;

/**
 * @brief Destroys a context from createGlContext()
 *
 * Delete your OpenGL objects first, while the context is still current. It
 * must not be current on any thread but this one.
 *
 * @param context  The context; null does nothing
 */
TOAST_API void destroyGlContext(void* context);

/**
 * @brief Makes a context current on the calling thread
 * @param context  The context, or null to release the current one so another thread can take it
 * @return False if that failed
 */
TOAST_API auto makeGlCurrent(void* context) -> bool;

/**
 * @brief Looks up an OpenGL function by name, with the signature that loaders such as glad expect
 * @param name  Name with its prefix, such as `glCreateShader`
 * @return The function, or null
 */
[[nodiscard]]
TOAST_API auto glProcAddress(const char* name) -> void*;

/// Shows what OpenGL drew in the window; does nothing when there's no window
TOAST_API void swapBuffers();

/**
 * @brief Sets how many screen refreshes swapBuffers() waits for, on the current context
 * @param interval  0 for no vsync, 1 for vsync, -1 for adaptive vsync
 * @return False if the driver doesn't support it
 */
TOAST_API auto setSwapInterval(i32 interval) -> bool;

/// Which window system a NativeHandle belongs to
enum class WindowSystem : u8 {
	none = 0,       ///< No window
	win32 = 1,      ///< Windows
	x11 = 2,        ///< X11
	wayland = 3,    ///< Wayland
	cocoa = 4       ///< macOS
};

/// The operating system's own handles for the window
struct NativeHandle {
	WindowSystem system = WindowSystem::none;    ///< Which of the types below to cast to
	void* window = nullptr;                      ///< `HWND`, X11 `Window`, `wl_surface*` or `NSWindow*`
	void* display = nullptr;                     ///< X11 `Display*` or `wl_display*`, null on the others
};

/**
 * @brief Returns the window's native handles, for creating a swapchain
 * @return The handles; WindowSystem::none with no window
 */
[[nodiscard]]
TOAST_API auto nativeHandle() -> NativeHandle;

/**
 * @brief Copies an image to the window and shows it, needs requestPlain()
 *
 * The image goes in the top left corner at its own size, so make it as big as
 * pixelSize().
 *
 * @param pixels  `width * height` pixels as `0xXXRRGGBB`, top row first
 * @param width   Width in pixels
 * @param height  Height in pixels
 * @return True if it was shown
 */
TOAST_API auto presentPixels(std::span<const u32> pixels, u32 width, u32 height) -> bool;

/**
 * @brief Returns the Vulkan instance extensions the window needs for a surface
 * @return Extension names (static strings), or empty with no window
 */
TOAST_API auto vulkanInstanceExtensions() -> std::vector<const char*>;

/**
 * @brief Creates a surface for the window
 * @param instance  A `VkInstance`
 * @return The `VkSurfaceKHR` as a number, or 0 on failure or with no window
 */
TOAST_API auto createVulkanSurface(void* instance) -> u64;

/**
 * @brief Destroys a surface from createVulkanSurface()
 * @param instance  The `VkInstance` it was made with
 * @param surface   The surface
 */
TOAST_API void destroyVulkanSurface(void* instance, u64 surface);

}

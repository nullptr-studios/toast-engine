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
 * @code
 * // renderer startup
 * auto extensions = toast::window::vulkanInstanceExtensions();
 * // ... create the VkInstance with them ...
 * const u64 surface = toast::window::createVulkanSurface(instance);
 * const auto [w, h] = toast::window::pixelSize();
 * @endcode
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

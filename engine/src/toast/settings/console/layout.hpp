/**
 * @file layout.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief Where each part of the console goes on screen, independent of how it's drawn
 *
 * The engine doesn't draw the console. A renderer extension takes a View from
 * Console::view(), calls layout() with its own text measuring function, and
 * draws rectangles and text where it says. Keeping the geometry here means
 * every renderer lays the console out the same way.
 *
 * @ingroup api_console
 */

#pragma once

#include <functional>
#include <string_view>
#include <toast/export.hpp>
#include <toast/settings/console/console.hpp>
#include <toast/types.hpp>
#include <vector>

namespace toast::console {

/// A rectangle in pixels, origin at the top left of the viewport
struct Rect {
	f32 x = 0.0F;    ///< Left edge
	f32 y = 0.0F;    ///< Top edge
	f32 w = 0.0F;    ///< Width
	f32 h = 0.0F;    ///< Height
};

/// One visible row of the completion popup
struct RowLayout {
	usize entry = 0;    ///< Index into View::completion entries
	Rect rect;          ///< Where the row goes
};

/// One visible line of the message log
struct LogLayout {
	usize line = 0;    ///< Index into View::log
	Rect rect;         ///< Where the line goes
};

/**
 * @brief The console's geometry for one frame
 *
 * From the bottom up: the input bar along the bottom edge, the completion
 * popup right above it, and the last messages above that.
 */
struct Layout {
	Rect bar;                       ///< Input line, full width, at the bottom
	Rect popup;                     ///< Completion box above the bar; zero-sized when there's nothing to complete
	std::vector<RowLayout> rows;    ///< Visible completion rows, scrolled so the selected one shows
	std::vector<LogLayout> log;     ///< Visible log lines, oldest first
	f32 padding = 0.0F;             ///< Inner padding, 15% of the line height
	f32 cursor_x = 0.0F;            ///< X of the text cursor, after the `> ` prompt
};

/// Most completion rows shown at once, more entries scroll with the selection
inline constexpr usize k_popup_rows = 12;

/**
 * @brief Lays the console out for a viewport
 *
 * The popup gets at most k_popup_rows (12) rows and at most half the viewport
 * height, and is up to 48 line heights wide. The log gets at most a quarter
 * of the height; lines that would go above the top edge are dropped.
 *
 * @code
 * const auto view = toast::console::Console::get().view();
 * const auto layout = toast::console::layout(view, width, height, line_height, [&](std::string_view text) {
 *     return font.measure(text);    // your renderer's text width in pixels
 * });
 * @endcode
 *
 * @param view         Snapshot from Console::view()
 * @param width        Viewport width in pixels
 * @param height       Viewport height in pixels
 * @param line_height  Height of one text line in pixels
 * @param measure      Returns the pixel width of a piece of text in the font you draw with
 * @return The geometry
 */
TOAST_API auto
    layout(const View& view, f32 width, f32 height, f32 line_height, const std::function<f32(std::string_view)>& measure)
        -> Layout;

}

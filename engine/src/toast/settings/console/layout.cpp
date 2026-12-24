/**
 * @file layout.cpp
 * @ingroup api_console
 */

#include "layout.hpp"

#include <algorithm>
#include <cmath>

namespace toast::console {

auto layout(const View& view, f32 width, f32 height, f32 line_height, const std::function<f32(std::string_view)>& measure)
    -> Layout {
	// Bar first
	// everything else stacks above it, so its y is the floor for the popup and the log
	Layout out;
	out.padding = line_height * 0.15F;

	const f32 bar_height = line_height + (2.0F * out.padding);
	out.bar = {0.0F, height - bar_height, width, bar_height};
	out.cursor_x = out.padding + measure("> ") + measure(std::string_view {view.text}.substr(0, view.cursor));

	// Popup
	// as many rows as there are entries, capped by k_popup_rows and by half the screen
	// The visible window scrolls only as far as needed to keep the selection on its last row
	const f32 row_height = line_height;
	const usize entries = view.completion.entries.size();
	const auto fit = static_cast<usize>(std::max(0.0F, std::floor(((height * 0.5F) - (2.0F * out.padding)) / row_height)));
	const usize rows = std::min({k_popup_rows, entries, fit});
	f32 top = out.bar.y;
	if (rows > 0) {
		const f32 popup_height = (static_cast<f32>(rows) * row_height) + (2.0F * out.padding);
		out.popup = {0.0F, out.bar.y - popup_height, std::min(width, 48.0F * line_height), popup_height};
		top = out.popup.y;

		const usize selected = std::min(view.selected, entries - 1);
		const usize first = selected >= rows ? selected - rows + 1 : 0;
		for (usize i = 0; i < rows; ++i) {
			out.rows.push_back({
			  first + i, {out.popup.x, out.popup.y + out.padding + (static_cast<f32>(i) * row_height), out.popup.w, row_height}
			});
		}
	}

	// Log
	// The newest lines that fit in a quarter of the screen, stacked upwards from whatever is topmost so far (popup or bar)
	const auto room = static_cast<usize>(std::max(0.0F, std::floor(height * 0.25F / line_height)));
	const usize shown = std::min(view.log.size(), room);
	for (usize i = 0; i < shown; ++i) {
		const usize line = view.log.size() - shown + i;
		const f32 y = top - (static_cast<f32>(shown - i) * line_height);
		if (y < 0.0F) {
			continue;
		}
		out.log.push_back({
		  line, {0.0F, y, width, line_height}
		});
	}
	return out;
}

}

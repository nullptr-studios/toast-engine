/**
 * @file input.hpp
 * @brief The public face of the input system: named actions, their bindings and their state this frame.
 * @api MINPUT_API
 */

#pragma once

#include <string>
#include <string_view>
#include <toast/types.hpp>

namespace minput {

//! [api]
/// A physical control an action can be bound to.
struct Control {
	enum class Device : u8 {
		key,
		mouse
	};
	Device device = Device::key;
	int code = 0;    ///< `SDL_Keycode` for keys, SDL button index (1 left, 2 middle, 3 right) for the mouse
};

/// Parses "space", "w", "left", "lshift", "mouse1"... Returns false for a name it doesn't know.
MINPUT_API auto parseControl(std::string_view name, Control& out) -> bool;

/// Adds a control to an action, creating the action if needed. An action can have any number of controls.
MINPUT_API void bind(std::string_view action, Control control);
/// Removes every control from an action.
MINPUT_API void unbind(std::string_view action);

/// Held right now (any of its controls is down).
MINPUT_API auto down(std::string_view action) -> bool;
/// Went down this frame.
MINPUT_API auto pressed(std::string_view action) -> bool;
/// Went up this frame.
MINPUT_API auto released(std::string_view action) -> bool;
/// `down(positive) - down(negative)`: -1, 0 or 1.
MINPUT_API auto axis(std::string_view negative, std::string_view positive) -> f32;
//! [api]

}

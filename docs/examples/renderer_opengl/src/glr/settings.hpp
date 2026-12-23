/**
 * @file settings.hpp
 * @brief The renderer's settings group, `glr`.
 */

#pragma once

#include <toast/settings/group.hpp>

namespace glr {

//! [settings]
/// Shows up under project settings and in the console as `glr.vsync`.
struct Settings : toast::params::Group<"glr"> {
	bool vsync = param(
	    &vsync, "vsync", true,
	    {.name = "Vsync", .kind = toast::params::Kind::user, .description = "Wait for the display before showing a frame"}
	);
};

/// The one instance. Touch it in init() so the group exists before settings load.
inline auto settings() -> Settings& {
	static Settings s;
	return s;
}

//! [settings]

}

/**
 * @file settings.hpp
 * @brief The physics settings group: gravity, shown in project settings and reachable with `set minphys.gravity`.
 */

#pragma once

#include <glm/vec3.hpp>
#include <toast/settings/group.hpp>

namespace minphys {

//! [settings]
struct Settings : toast::params::Group<"minphys"> {
	glm::vec3 gravity = param(
	    &gravity, "gravity", glm::vec3(0.0F, 0.0F, -9.81F),
	    {.name = "Gravity", .unit = "m/s²", .description = "Acceleration on every dynamic box"}
	);
	bool paused = param(&paused, "paused", false, {.name = "Paused", .kind = toast::params::Kind::debug});
};

auto settings() -> Settings&;
//! [settings]

}

// Tutorial 6. The settings group of the Score extension.

#pragma once

#include <toast/settings/group.hpp>

namespace score {

// [settings]
struct Settings : toast::params::Group<"score"> {
	f32 multiplier = param(
	    &multiplier, "multiplier", 1.0F,
	    {.name = "Multiplier", .min = 0.0F, .max = 10.0F, .description = "Every add() is scaled by this"}
	);
	i32 goal = param(
	    &goal, "goal", 100,
	    {.name = "Goal", .min = 0, .description = "ScoreGoalReached fires when the total reaches this; 0 turns it off"}
	);
	bool log_changes = param(
	    &log_changes, "log_changes", false,
	    {.name = "Log changes", .kind = toast::params::Kind::debug, .description = "Logs every change to the total"}
	);
};

auto settings() -> Settings&;
// [settings]

}

/**
 * @file event_params.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief Settings for event dispatch: the slow-event warning and per-event logging
 * @ingroup api_events
 */

#pragma once

#include <toast/export.hpp>
#include <toast/settings/group.hpp>
#include <toast/types.hpp>

namespace event {

/**
 * @brief The `events` parameter group, read by pollEvents() at the start of each dispatch
 *
 * Both knobs cost a `steady_clock::now()` pair per event when on, so leave
 * them off outside of profiling.
 *
 * @see @ref manual_settings
 */
struct EventParams : toast::params::Group<"events"> {
	/// Shorthand for the parameter kind enum
	using Kind = toast::params::Kind;

	/// `events.dispatch.slow_warning`: warn when one event's callbacks take longer than this many ms, 0 (default) is off, max 1000
	f32 slow_warning = param(
	    &slow_warning, "dispatch.slow_warning", 0.0F,
	    {.name = "Slow event warning",
			 .min = 0.0F,
			 .max = 1000.0F,
			 .unit = "ms",
			 .description = "Log an event whose listeners take longer than this. 0 is off"}
	);
	/// `events.dispatch.log`: log every event's type and dispatch time at info level; debug kind, default off, wins over
	/// `slow_warning` when both are set
	bool log_dispatch = param(
	    &log_dispatch, "dispatch.log", false,
	    {.name = "Log events", .kind = Kind::debug, .description = "Write the type of every event as it is dispatched"}
	);
};

/**
 * @brief Returns the event settings, registering them on first call
 *
 * Engine::init() calls it once so the group exists before the settings
 * files load.
 *
 * @return The single instance, alive until exit
 */
TOAST_API auto eventParams() -> EventParams&;

}

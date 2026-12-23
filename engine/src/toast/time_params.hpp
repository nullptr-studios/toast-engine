/**
 * @file time_params.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief The `time` settings grou
 * @ingroup api_time
 */

#pragma once

#include <toast/export.hpp>
#include <toast/settings/group.hpp>
#include <toast/types.hpp>

namespace toast {

/**
 * @brief Project settings that control game time and the fixed step
 *
 * Keys, defaults and limits:
 *
 * | Key                   | Default | Range       | What it does |
 * |-----------------------|---------|-------------|--------------|
 * | `time.scale`          | 1.0     | 0 to 100    | Multiplies Time::delta(). 0 freezes game time |
 * | `time.max_delta`      | 1/15 s  | 0.001 to 1  | Longest delta one frame may report |
 * | `time.fixed.rate`     | 60 Hz   | 15 to 240   | Fixed steps per second |
 * | `time.fixed.max_steps`| 8       | 1 to 32     | Most fixed steps per frame |
 * | `time.fixed.max_burst`| 0.1 s   | 0 to 1      | Real-time budget for catch-up steps (advanced) |
 *
 * Engine::init() wires `scale` and `max_delta` to Time::scale() and
 * Time::setMaxDelta() so edits apply live. The fixed values are read every
 * frame by the Accumulator.
 *
 * @see @ref manual_time, @ref manual_settings
 */
struct TimeParams : params::Group<"time"> {
	using Kind = params::Kind;    ///< Shorthand for the param kind enum

	/// `time.scale`: game speed multiplier
	f32 scale = param(
	    &scale, "scale", 1.0F,
	    {.name = "Time scale", .min = 0.0F, .max = 100.0F, .description = "Speed of game time. 1 is normal, 0 stops it"}
	);
	/// `time.max_delta`: clamp on one frame's delta, in seconds
	f32 max_delta = param(
	    &max_delta, "max_delta", 1.0F / 15.0F,
	    {.name = "Longest frame",
			 .min = 0.001F,
			 .max = 1.0F,
			 .unit = "s",
			 .description = "A slower frame is cut to this, so a hitch does not become a huge step"}
	);
	/// `time.fixed.rate`: fixed steps per second
	f64 fixed_rate = param(
	    &fixed_rate, "fixed.rate", 60.0,
	    {.name = "Fixed rate", .min = 15.0, .max = 240.0, .unit = "Hz", .description = "Fixed steps per second (fixedTick)"}
	);
	/// `time.fixed.max_steps`: cap on steps per frame
	u32 max_steps = param(
	    &max_steps, "fixed.max_steps", 8,
	    {.name = "Max steps", .min = 1, .max = 32, .description = "Most fixed steps one frame may catch up with"}
	);
	/// `time.fixed.max_burst`: real seconds a catch-up may take after its first step
	f64 max_burst = param(
	    &max_burst, "fixed.max_burst", 0.1,
	    {.name = "Max burst",
			 .min = 0.0,
			 .max = 1.0,
			 .unit = "s",
			 .kind = Kind::advanced,
			 .description = "Most real time a catch-up may take after its first step"}
	);

	/// `time.fixed.parallel`: whether node fixedTick() functions run in waves or one at a time
	bool fixed_parallel = param(
	    &fixed_parallel, "fixed.parallel", true,
	    {.name = "Parallel fixed tick",
			 .kind = Kind::advanced,
			 .description = "Run fixedTick in waves on the worker threads. Off runs it one node at a time on the main thread"}
	);

	/**
	 * @brief Returns the fixed step length
	 * @return `1 / fixed_rate`, or 1/60 if the rate isn't positive
	 */
	[[nodiscard]]
	auto fixedDelta() const noexcept -> f64 {
		return fixed_rate > 0.0 ? 1.0 / fixed_rate : 1.0 / 60.0;
	}
};

/**
 * @brief Returns the engine's `time` settings group
 * @return The singleton, created on first use
 */
TOAST_API auto timeParams() -> TimeParams&;

}

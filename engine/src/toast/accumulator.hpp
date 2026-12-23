/**
 * @file accumulator.hpp
 * @author Xein
 * @date 09 Sep 2026
 * @brief The fixed-step accumulator behind every `fixedTick()`
 * @ingroup api_time
 */

#pragma once

#include <toast/export.hpp>
#include <toast/types.hpp>

namespace toast {

/// What one Accumulator::tick() call did
struct StepResult {
	u32 steps = 0;                       ///< Fixed steps run this frame
	f64 alpha = 0.0;                     ///< Leftover time as a fraction of a step, in [0, 1)
	bool dropped_time = false;           ///< True if leftover time was thrown away to stop a spiral
	bool time_budget_reached = false;    ///< True if the loop stopped because it ran past `time.fixed.max_burst`
};

/**
 * @brief Turns variable frame time into a whole number of fixed steps
 *
 * Each frame you add the frame's delta, and tick() runs your step function as
 * many times as a whole fixed step fits, carrying the remainder to the next
 * frame. The time between every frame can be set at `time.fixed.rate` (60Hz by
 * default).
 *
 * Two limits stop a slow frame from snowballing. A frame runs at most
 * `time.fixed.max_steps` steps (8 by default), and after the first step it
 * stops once it has spent `time.fixed.max_burst` seconds of real time (0.1 by
 * default). Whatever is still owed after that is dropped, not carried, so the
 * simulation slows down instead of freezing. Frame delta is also capped
 * earlier by `time.max_delta` (1/15 s by default) in Time, so one hitch is at
 * most four steps at 60 Hz.
 *
 * The engine owns one and runs it once per frame in Engine::tick(). The static
 * getters let any code read the step size and the last frame's result.
 *
 * @code
 * // inside a node or extension: interpolate between the last two fixed states
 * const f64 a = toast::Accumulator::alpha();
 * const glm::vec3 drawn = glm::mix(m_previous_position, m_position, static_cast<f32>(a));
 * @endcode
 *
 * @see TimeParams, @ref manual_time
 */
class TOAST_API Accumulator {
public:
	/**
	 * @brief Returns the length of one fixed step in seconds
	 * @return `1 / time.fixed.rate`, 1/60 by default
	 */
	[[nodiscard]]
	static auto fixedDelta() -> f64;

	/**
	 * @brief Returns the most steps one frame may run
	 * @return `time.fixed.max_steps`
	 */
	[[nodiscard]]
	static auto maxSteps() -> u32;

	/**
	 * @brief Returns the interpolation fraction from the engine's last fixed-step pass.\
	 * @return How far the leftover time is into the next step, from 0 up to but not including 1; use it to blend the
	 *         previous and current physics state when drawing
	 * @threadsafe
	 */
	[[nodiscard]]
	static auto alpha() noexcept -> f64;

	/**
	 * @brief Returns how many fixed steps the engine ran in its last frame
	 * @return 0 on a frame too short to owe a step, at most maxSteps()
	 * @threadsafe
	 */
	[[nodiscard]]
	static auto frameSteps() noexcept -> u32;

	/**
	 * @brief Adds @p dt and runs @p step once per whole fixed step owed
	 *
	 * Also publishes the result for alpha() and frameSteps(). If you run your
	 * own Accumulator (a sub-simulation at its own rate, say), note that it
	 * overwrites those shared values too.
	 *
	 * @tparam Fn   Any callable with no arguments
	 * @param dt    Frame delta in seconds, normally Time::delta()
	 * @param step  Called once per fixed step
	 * @return What happened this frame
	 */
	template<typename Fn>
	auto tick(f64 dt, Fn&& step) -> StepResult {
		m_accumulated += dt;
		StepResult result;
		const f64 fixed_delta = fixedDelta();
		const u32 max_steps = maxSteps();
		const f64 start = now();

		while (m_accumulated >= fixed_delta && result.steps < max_steps) {
			if (result.steps > 0 && now() - start >= maxBurst()) {
				result.time_budget_reached = true;
				break;
			}
			step();
			m_accumulated -= fixed_delta;
			++result.steps;
		}

		// If a brake fired, carrying the debt would make the next frame even
		// longer (the spiral of death :3)
		// Drop it all; the remainder after this is always less than one step,
		// which keeps alpha in the [0, 1) range
		if (m_accumulated >= fixed_delta) {
			dropped(m_accumulated);
			m_accumulated = 0.0;
			result.dropped_time = true;
		}

		result.alpha = m_accumulated / fixed_delta;
		publish(result);
		return result;
	}

	/// Throws away any carried-over time
	void reset() noexcept { m_accumulated = 0.0; }

private:
	/**
	 * @brief Returns steady-clock time in seconds
	 * @return Seconds since the clock's epoch
	 */
	static auto now() -> f64;
	/**
	 * @brief Returns `time.fixed.max_burst`
	 * @return Real-time budget in seconds for the steps after the first
	 */
	static auto maxBurst() -> f64;
	/**
	 * @brief Logs dropped time at trace level
	 * @param seconds  Time that was thrown away
	 */
	static void dropped(f64 seconds);
	/**
	 * @brief Stores @p result for alpha() and frameSteps()
	 * @param result  This frame's result
	 */
	static void publish(const StepResult& result) noexcept;

	f64 m_accumulated = 0.0;    ///< Time owed to the simulation
};

}

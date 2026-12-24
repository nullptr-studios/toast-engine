/**
 * @file time.hpp
 * @author Alexey Gurov
 * @date 15 May 2025
 * @brief Frame time for the simulation and the renderer
 * @ingroup api_time
 */

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <toast/export.hpp>
#include <toast/types.hpp>

namespace toast {
class Engine;
}

/// A consistent copy of every Time value, taken with Time::snapshot()
struct TOAST_API TimeSnapshot {
	f64 delta = 0.0;           ///< Scaled, clamped simulation delta in seconds; 0 while paused
	f64 raw_delta = 0.0;       ///< Unscaled, unclamped wall time of the last frame
	f64 render_delta = 0.0;    ///< Wall time between the last two Time::renderTick() calls
	f64 uptime = 0.0;          ///< Seconds since Time was created
	u64 frame = 0;             ///< Simulation frame counter
	u64 render_frame = 0;      ///< Render frame counter
	bool paused = false;       ///< Whether the last simulation frame was paused
};

/**
 * @brief The engine clock: simulation delta, render delta, pause and time scale
 *
 * Note that Time lives in the global namespace, not in `toast`
 *
 * There are two clocks. Engine::tick() advances the simulation clock once per
 * frame with tick(). A renderer that runs on its own thread advances the
 * render clock with renderTick() once per presented frame. Each writer
 * publishes its values under a sequence lock, so any thread can read them
 * without blocking: the single-value getters are one atomic load, and
 * snapshot() gives you every value from the same frame.
 *
 * The simulation delta is `min(raw * scale, max_delta)`, and exactly 0 while
 * paused. The defaults come from the `time` settings group: scale 1,
 * max_delta 1/15 s. Use delta() for gameplay, rawDelta() for things that must
 * keep running while the game is paused or slowed (UI animation, timers in
 * the editor).
 *
 * There's one instance, owned by the Engine; you never make one
 *
 * @code
 * void Mover::tick() {
 *     position += velocity * static_cast<f32>(Time::delta());
 * }
 * @endcode
 *
 * @threadsafe
 * @see TimeParams, toast::Accumulator, @ref manual_time
 */
class TOAST_API Time final {
	using clock_t = std::chrono::high_resolution_clock;    ///< Clock behind every delta
	using time_point_t = clock_t::time_point;              ///< A reading of clock_t
	friend class toast::Engine;

public:
	Time(const Time&) = delete;
	auto operator=(const Time&) -> Time& = delete;
	Time(Time&&) = delete;
	auto operator=(Time&&) -> Time& = delete;

	/// Clears the instance get() returns; the Engine destroys Time during its own teardown
	~Time();

	/**
	 * @brief Returns the instance; asserts if the engine hasn't created it
	 * @return The Time singleton
	 */
	static auto get() noexcept -> Time&;

	/**
	 * @brief Advances the simulation clock and publishes delta, raw delta, frame and paused
	 *
	 * Engine::tick() calls it first thing. Don't call it yourself
	 *
	 * @mainthread
	 */
	void tick() noexcept;
	/**
	 * @brief Advances the render clock and publishes render delta and render frame
	 *
	 * For the renderer to call once per presented frame, from whichever thread
	 * it renders on. Only one thread may call it.
	 */
	void renderTick() noexcept;

	/**
	 * @brief Returns the simulation delta of the current frame
	 * @return Seconds, already scaled and clamped; 0 while paused
	 */
	static auto delta() noexcept -> f64;
	/**
	 * @brief Returns the wall time of the last frame, ignoring scale, clamp and pause
	 * @return Seconds
	 */
	static auto rawDelta() noexcept -> f64;
	/**
	 * @brief Returns the time between the last two renderTick() calls
	 * @return Seconds; 0 until the renderer has ticked twice
	 */
	static auto renderDelta() noexcept -> f64;

	/**
	 * @brief Returns the simulation frame counter
	 * @return Frames since start; the first tick makes it 1
	 */
	static auto frame() noexcept -> u64;
	/**
	 * @brief Returns the render frame counter
	 * @return Number of renderTick() calls so far
	 */
	static auto renderFrame() noexcept -> u64;

	/**
	 * @brief Reads every value at once, retrying until both clocks give a consistent set
	 * @return The values; `uptime` is read fresh at the end
	 */
	static auto snapshot() noexcept -> TimeSnapshot;

	/**
	 * @brief Returns the time scale
	 * @return The multiplier applied to delta(); 1 is normal speed
	 */
	static auto scale() noexcept -> f64;
	/**
	 * @brief Sets the time scale, applies from the next tick()
	 *
	 * The `time.scale` setting calls this when it changes, so a value set here
	 * is overwritten the next time someone edits that setting
	 *
	 * @param value  New multiplier, 0 freezes game time without pausing
	 */
	static void scale(f64 value);

	/// Makes delta() return 0 from the next tick() on, rawDelta() keeps running
	static void pause() noexcept;
	/// Undoes pause()
	static void resume() noexcept;
	/**
	 * @brief Returns whether pause() is in effect
	 * @return The flag right now; may be ahead of the snapshot's `paused` by one frame
	 */
	static auto paused() noexcept -> bool;

	/**
	 * @brief Returns simulation ticks per second, from the last delta
	 * @return `1 / delta()`, or 0 when the delta is 0 (paused)
	 */
	static auto tps() noexcept -> f64;
	/**
	 * @brief Returns rendered frames per second, from the last render delta
	 * @return `1 / renderDelta()`, or 0 before the renderer ticks
	 */
	static auto fps() noexcept -> f64;

	/**
	 * @brief Returns seconds since the engine started
	 * @return Wall time since Time was constructed
	 */
	static auto uptime() noexcept -> f64;
	/**
	 * @brief Returns the system clock
	 * @return Seconds since the Unix epoch
	 */
	static auto system() noexcept -> f64;
	/**
	 * @brief Sets the clamp on one frame's delta, bound to the `time.max_delta` setting
	 * @param delta  Longest delta in seconds; 1/15 by default
	 */
	static void setMaxDelta(f64 delta);

private:
	/// Starts every clock at now and registers the instance; only the Engine creates one, and only once
	Time();
	static inline Time* instance = nullptr;       ///< The singleton every static getter reads

	std::atomic<f64> m_max_delta {1.0 / 15.0};    ///< Clamp applied in tick()
	std::atomic<f64> m_delta_scale {1.0};         ///< Time scale applied in tick()

	// main thread state
	time_point_t m_now;           ///< Clock reading of the current tick
	time_point_t m_previous;      ///< Clock reading of the previous tick
	time_point_t m_start_time;    ///< Construction time, for uptime()
	u64 m_sim_frame = 0;          ///< Simulation frame count, written only by tick()

	// render thread state
	time_point_t m_now_render;                                ///< Clock reading of the current render tick
	time_point_t m_previous_render;                           ///< Clock reading of the previous render tick
	u64 m_render_count = 0;                                   ///< Render frame count, written only by renderTick()

	alignas(64) std::atomic<f64> m_pub_delta {0.0};           ///< Published delta
	std::atomic<f64> m_pub_raw_delta {0.0};                   ///< Published raw delta
	std::atomic<u64> m_pub_frame {0};                         ///< Published frame number
	std::atomic<u32> m_sim_seq {0};                           ///< Sequence lock for the simulation values; odd while writing
	std::atomic<bool> m_pub_paused {false};                   ///< Published paused flag
	std::atomic<bool> m_paused {false};                       ///< Live paused flag set by pause() and resume()

	alignas(64) std::atomic<f64> m_pub_render_delta {0.0};    ///< Published render delta
	std::atomic<u64> m_pub_render_frame {0};                  ///< Published render frame number
	std::atomic<u32> m_render_seq {0};                        ///< Sequence lock for the render values
};

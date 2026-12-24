/**
 * @file score.hpp
 * @brief The public face of the Score extension: the service interface and its events.
 *
 * Nothing in here is exported from the DLL (it's all inline), so the line below tells the build to
 * copy this header into include/ anyway, where other extensions can include it.
 *
 * @api SCORE_API
 */

#pragma once

#include <string>
#include <string_view>
#include <toast/events/event.hpp>
#include <toast/types.hpp>

namespace score {

// [service]
/// The score keeper. Get it with toast::services::get<score::IScore>(); null while Score isn't loaded.
struct IScore {
	static constexpr std::string_view service_name = "score.keeper";

	virtual ~IScore() = default;

	/// Adds points (negative takes them away), scaled by `score.multiplier`. Safe from any thread.
	virtual void add(i32 points, std::string_view reason) = 0;
	/// The current total. Safe from any thread.
	[[nodiscard]]
	virtual auto total() const -> i32 = 0;
	/// Back to zero. Safe from any thread.
	virtual void reset() = 0;
};

// [service]

// [events]
/// Sent after every change to the total. Lua: Events.ScoreChanged.
struct ScoreChanged : event::Event<ScoreChanged> {
	i32 total = 0;         ///< New total.
	i32 delta = 0;         ///< What was added, after the multiplier.
	std::string reason;    ///< Whatever the caller passed; may be empty.

	// An event needs a constructor for event::send(). Parameters in field order also make it sendable from Lua.
	ScoreChanged(i32 total, i32 delta, std::string reason) : total(total), delta(delta), reason(std::move(reason)) { }
};

/// Sent once when the total first reaches `score.goal`. Lua: Events.ScoreGoalReached.
struct ScoreGoalReached : event::Event<ScoreGoalReached> {
	i32 total = 0;    ///< Total at the moment the goal was passed.
	i32 goal = 0;     ///< The goal it passed.

	ScoreGoalReached(i32 total, i32 goal) : total(total), goal(goal) { }
};

// [events]

}

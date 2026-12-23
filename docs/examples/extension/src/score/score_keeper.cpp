// Tutorial 6. The implementation of IScore.

#include "score_keeper.hpp"

#include <cmath>
#include <toast/log.hpp>

namespace score {

// [add]
void ScoreKeeper::add(i32 points, std::string_view reason) {
	const i32 delta = static_cast<i32>(std::lround(static_cast<f32>(points) * m_multiplier.load()));
	const i32 total = m_total.fetch_add(delta) + delta;

	// event::send is safe from any thread; listeners run on the main thread next frame
	event::send<ScoreChanged>(total, delta, std::string(reason));
	if (m_log.load()) {
		TOAST_INFO("Score", "{:+} ({}) = {}", delta, reason.empty() ? "no reason" : reason, total);
	}

	const i32 goal = m_goal.load();
	if (goal > 0 && total >= goal && !m_goal_sent.exchange(true)) {
		event::send<ScoreGoalReached>(total, goal);
	}
}

// [add]

void ScoreKeeper::reset() {
	m_total = 0;
	m_goal_sent = false;
	event::send<ScoreChanged>(0, 0, std::string("reset"));
}

void ScoreKeeper::configure(f32 multiplier, i32 goal, bool log) {
	m_multiplier = multiplier;
	m_goal = goal;
	m_log = log;
}

}

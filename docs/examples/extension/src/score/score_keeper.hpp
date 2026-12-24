// Tutorial 6. The implementation of IScore. Private to the extension: other code only sees IScore.

#pragma once

#include "score.hpp"

#include <atomic>

namespace score {

// [keeper]
class ScoreKeeper final : public IScore {
public:
	void add(i32 points, std::string_view reason) override;

	[[nodiscard]]
	auto total() const -> i32 override {
		return m_total.load();
	}

	void reset() override;

	/// Settings are read on the main thread; the keeper keeps copies it can read from any thread.
	void configure(f32 multiplier, i32 goal, bool log);

private:
	std::atomic<i32> m_total {0};
	std::atomic<f32> m_multiplier {1.0F};
	std::atomic<i32> m_goal {0};
	std::atomic<bool> m_log {false};
	std::atomic<bool> m_goal_sent {false};
};

// [keeper]

}

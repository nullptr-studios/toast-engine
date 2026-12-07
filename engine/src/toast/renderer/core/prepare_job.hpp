#pragma once

#include <atomic>
#include <functional>
#include <future>
#include <memory>
#include <toast/thread_pool.hpp>
#include <utility>

namespace renderer {

/// CPU frame preparation started on a pool worker; join() runs it inline when no worker has picked it up yet, so a
/// pool busy with tick work never makes the render thread wait longer than doing it itself
class PrepareJob {
public:
	PrepareJob() = default;
	PrepareJob(const PrepareJob&) = delete;
	auto operator=(const PrepareJob&) -> PrepareJob& = delete;

	~PrepareJob() { join(); }

	void start(std::move_only_function<void()> work) {
		join();
		auto state = std::make_shared<State>();
		state->work = std::move(work);
		m_done = toast::ThreadPool::push([state] {
			if (!state->claimed.exchange(true, std::memory_order_acq_rel)) {
				state->work();
			}
		});
		m_state = std::move(state);
	}

	[[nodiscard]]
	auto active() const noexcept -> bool {
		return m_state != nullptr;
	}

	/// @returns false when no job was started since the last join
	auto join() -> bool {
		if (m_state == nullptr) {
			return false;
		}
		auto state = std::move(m_state);
		if (!state->claimed.exchange(true, std::memory_order_acq_rel)) {
			state->work();
		} else {
			m_done.get();
		}
		m_done = {};
		return true;
	}

private:
	struct State {
		std::atomic_bool claimed {false};
		std::move_only_function<void()> work;
	};

	std::shared_ptr<State> m_state;
	std::future<void> m_done;
};

}

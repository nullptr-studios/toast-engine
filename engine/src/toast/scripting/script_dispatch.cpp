/**
 * @file script_dispatch.cpp
 * @ingroup api_scripting
 */

#include "script_dispatch.hpp"

#include "lua_state.hpp"
#include "scripting_params.hpp"

#include <toast/world/wave_executor.hpp>

namespace scripting {

namespace _detail {

/// One queued call and the interpreter it has to run on
struct DispatchJob {
	usize vm_index = 0;                     ///< Interpreter to lock before running
	std::move_only_function<void()> run;    ///< The call itself
};

// pool is far smaller so interpreters past this are untracked
/// Size of the per-interpreter waiting counters; the pool is 1 + worker count, far below this
constexpr usize k_tracked_interpreters = 1024;

/// Guards g_dispatch_queue, leaked so it outlives other statics during shutdown
static auto& g_dispatch_mutex = *new std::mutex();    // NOLINT
/// Jobs waiting for the next deliver()
static auto& g_dispatch_queue = *new std::vector<DispatchJob>();    // NOLINT
/// Queue size mirror so pending() and the fast path in deliver() skip the mutex
static std::atomic<usize> g_dispatch_pending {0};    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
/// Set while this thread is inside deliver(), to stop re-entry
static thread_local bool t_dispatch_delivering = false;    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// Jobs queued but not finished, per interpreter; mustQueue() reads it
static std::array<std::atomic<usize>, k_tracked_interpreters> g_waiting_jobs {};    // NOLINT

/**
 * @brief Counts a job queued for an interpreter
 * @param vm_index The interpreter
 */
static void markQueued(usize vm_index) noexcept {
	if (vm_index < k_tracked_interpreters) {
		g_waiting_jobs[vm_index].fetch_add(1, std::memory_order_release);
	}
}

/**
 * @brief Uncounts a job once it ran or was dropped
 * @param vm_index The interpreter it was for
 */
static void markFinished(usize vm_index) noexcept {
	if (vm_index < k_tracked_interpreters) {
		g_waiting_jobs[vm_index].fetch_sub(1, std::memory_order_release);
	}
}

/// Calls markFinished() when a delivered job leaves scope, even if its interpreter couldn't be locked
class FinishedJob {
public:
	/// @param vm_index Interpreter whose counter to drop
	explicit FinishedJob(usize vm_index) noexcept : m_vm_index(vm_index) { }

	/// Drops the counter
	~FinishedJob() { markFinished(m_vm_index); }

	FinishedJob(const FinishedJob&) = delete;                       ///< Not copyable
	auto operator=(const FinishedJob&) -> FinishedJob& = delete;    ///< Not copyable
	FinishedJob(FinishedJob&&) = delete;                            ///< Not movable
	auto operator=(FinishedJob&&) -> FinishedJob& = delete;         ///< Not movable

private:
	usize m_vm_index;                                               ///< Interpreter the job was for
};
}

using namespace _detail;

void ScriptDispatch::enqueue(usize vm_index, std::move_only_function<void()> job) {
	if (!job) {
		return;
	}
	std::scoped_lock lock(g_dispatch_mutex);
	g_dispatch_queue.push_back(DispatchJob {.vm_index = vm_index, .run = std::move(job)});
	g_dispatch_pending.store(g_dispatch_queue.size(), std::memory_order_release);
	markQueued(vm_index);
}

auto ScriptDispatch::mustQueue(usize vm_index) noexcept -> bool {
	if (vm_index >= k_tracked_interpreters || g_waiting_jobs[vm_index].load(std::memory_order_acquire) == 0) {
		return false;
	}
	return LuaState::exists() && LuaState::ownsAnyState() && !LuaState::ownedByCurrentThread(vm_index);
}

auto ScriptDispatch::pending() noexcept -> usize {
	return g_dispatch_pending.load(std::memory_order_acquire);
}

auto ScriptDispatch::deliver(int max_rounds) -> usize {
	if (g_dispatch_pending.load(std::memory_order_acquire) == 0 || t_dispatch_delivering || !LuaState::exists() ||
	    LuaState::ownsAnyState()) {
		return 0;
	}

	// Only a thread that owns no interpreter delivers, so every lock() below may wait and can't deadlock.
	// Each round takes the whole queue at once; jobs that queue more jobs land in the next round, and
	// max_rounds caps a ping-pong between two scripts that keep calling each other.
	ZoneScopedN("Lua dispatch");    // NOLINT
	t_dispatch_delivering = true;
	usize delivered = 0;
	for (int round = 0; round < max_rounds; ++round) {
		std::vector<DispatchJob> batch;
		{
			std::scoped_lock lock(g_dispatch_mutex);
			batch.swap(g_dispatch_queue);
			g_dispatch_pending.store(0, std::memory_order_release);
		}
		if (batch.empty()) {
			break;
		}

		std::atomic<usize> ran {0};
		auto run_job = [&batch, &ran](usize index) {
			DispatchJob& job = batch[index];
			const FinishedJob finished(job.vm_index);
			LuaState::Lock guard = LuaState::get().lock(job.vm_index);
			if (!guard) {
				return;
			}
			job.run();
			ran.fetch_add(1, std::memory_order_relaxed);
		};

		// Big batches go parallel: one wave job per interpreter, holding that interpreter's jobs in queue
		// order (so per-target ordering is kept), largest first so the longest job starts earliest. Small
		// batches, or batches that all target one interpreter, run inline in queue order.
		// A job whose lock() fails (only an out-of-range index, since nothing here owns an interpreter) is
		// dropped, but still counted finished.
		std::vector<toast::_detail::WaveJob> jobs;
		if (batch.size() >= static_cast<usize>(scriptingParams().parallel_batch) && toast::ThreadPool::workerCount() > 1) {
			std::unordered_map<usize, usize> job_of_interpreter;
			for (usize index = 0; index < batch.size(); ++index) {
				const auto [slot, inserted] = job_of_interpreter.try_emplace(batch[index].vm_index, jobs.size());
				if (inserted) {
					jobs.push_back(toast::_detail::WaveJob {.items = {}, .interpreters = {batch[index].vm_index}});
				}
				jobs[slot->second].items.push_back(index);
			}
		}
		if (jobs.size() > 1) {
			std::ranges::stable_sort(jobs, [](const toast::_detail::WaveJob& lhs, const toast::_detail::WaveJob& rhs) {
				return lhs.items.size() > rhs.items.size();
			});
			toast::_detail::runJobs(jobs, batch.size(), run_job, {.non_blocking = false, .label = "Lua dispatch worker"});
		} else {
			for (usize index = 0; index < batch.size(); ++index) {
				run_job(index);
			}
		}
		delivered += ran.load(std::memory_order_relaxed);
	}
	t_dispatch_delivering = false;
	return delivered;
}

void ScriptDispatch::clear() noexcept {
	std::vector<DispatchJob> dropped;
	{
		std::scoped_lock lock(g_dispatch_mutex);
		dropped.swap(g_dispatch_queue);
		g_dispatch_pending.store(0, std::memory_order_release);
	}
	for (const DispatchJob& job : dropped) {
		markFinished(job.vm_index);
	}
}

}

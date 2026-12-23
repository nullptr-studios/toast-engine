/**
 * @file wave_executor.cpp
 * @ingroup api_ticking
 */

#include "wave_executor.hpp"

#if defined(_M_X64) || defined(__x86_64__)
#include <immintrin.h>
#endif
#include <algorithm>
#include <thread>
#include <toast/scripting/lua_state.hpp>
#include <toast/world/world_params.hpp>

namespace toast::_detail {

/// Tells the CPU we're spinning (`pause` on x86-64, a yield elsewhere)
static inline void cpuRelax() noexcept {
#if defined(_M_X64) || defined(__x86_64__)
	_mm_pause();
#else
	std::this_thread::yield();
#endif
}

/// Helpers queued on the pool and not started yet, across every running wave; caps queue growth
static std::atomic<usize> g_queued_helpers {0};    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// Per scripted job: the next item to run and a try-lock so one thread at a time works on the job; own cache line
struct alignas(64) Claim {
	std::atomic<usize> next {0};    ///< Index into the job's items of the next one to run
	std::atomic<u8> held {0};       ///< 1 while a thread is running one of the job's items
};

/// Shared state of one runJobs() call, held by shared_ptr because queued helpers may start after the call returned
struct Run {
	/**
	 * @brief Sets up claims for the scripted prefix and the counters
	 * @param scripted_jobs Number of scripted jobs at the front of the list
	 * @param items         Total item count
	 */
	Run(usize scripted_jobs, usize items) : claims(scripted_jobs), next_plain(scripted_jobs), remaining(items) { }

	std::vector<Claim> claims;         ///< One per scripted job
	std::atomic<usize> next_plain;     ///< Next plain job index to hand out; starts after the scripted ones
	std::atomic<usize> remaining;      ///< Items not finished yet; the caller waits for zero
	std::atomic<usize> starts {0};     ///< Spreads threads over scripted jobs by giving each a different start
	std::atomic<usize> entered {0};    ///< Threads that entered the work loop; ends the caller's grace wait
	std::atomic<int> inside {0};       ///< Threads currently inside the loop; the caller waits for zero
};

/// RAII counter for Run::inside, so runJobs() can't return while a helper still touches `jobs` or `run_item`
class Inside {
public:
	/**
	 * @brief Counts the current thread in
	 * @param run The shared run state
	 */
	explicit Inside(Run& run) noexcept : m_run(run) { m_run.inside.fetch_add(1); }

	/// Counts the thread out and wakes the caller if it was the last one
	~Inside() {
		if (m_run.inside.fetch_sub(1) == 1) {
			m_run.inside.notify_all();
		}
	}

	Inside(const Inside&) = delete;
	auto operator=(const Inside&) -> Inside& = delete;
	Inside(Inside&&) = delete;
	auto operator=(Inside&&) -> Inside& = delete;

private:
	Run& m_run;    ///< The run being counted
};

/**
 * @brief Marks one item finished and wakes the waiting caller on the last one
 * @param run The shared run state
 */
static void finishItem(Run& run) noexcept {
	if (run.remaining.fetch_sub(1) == 1) {
		run.remaining.notify_all();
	}
}

/**
 * @brief Marks a batch of items finished and wakes the waiting caller if that was the rest
 * @param run   The shared run state
 * @param count Items in the batch
 */
static void finishItems(Run& run, size_t count) noexcept {
	if (run.remaining.fetch_sub(count) == count) {
		run.remaining.notify_all();
	}
}

/// Most plain jobs one thread takes per grab; smaller batches balance better, larger ones touch the counter less
constexpr size_t k_max_plain_batch = 32;

void runJobs(const std::vector<WaveJob>& jobs, usize item_count, ItemRunner run_item, const ExecuteOptions& options) {
	if (jobs.empty() || item_count == 0) {
		return;
	}

	// scripted jobs are the prefix of the list (planWave() puts them there)
	usize scripted = 0;
	while (scripted < jobs.size() && !jobs[scripted].interpreters.empty()) {
		++scripted;
	}
	const auto run = std::make_shared<Run>(scripted, item_count);

	// plain batch size: aim for about 8 grabs per worker, clamped to [1, 32]
	const size_t plain_jobs = jobs.size() - scripted;
	const size_t plain_batch =
	    std::clamp<size_t>(plain_jobs / (std::max<size_t>(ThreadPool::workerCount(), 1) * 8), 1, k_max_plain_batch);

	auto work = [run, &jobs, run_item, scripted, plain_batch, non_blocking = options.non_blocking, label = options.label] {
		// the work loop every participating thread runs, helpers and caller alike
		// A helper that starts late (the wave already finished) sees remaining == 0 and leaves without touching jobs
		Run& state = *run;
		const Inside inside(state);
		state.entered.fetch_add(1, std::memory_order_relaxed);
		if (state.remaining.load() == 0) {
			return;
		}

		std::optional<scripting::LuaState::NonBlockingScope> no_waiting;
		if (non_blocking) {
			no_waiting.emplace();
		}
		ZoneScoped;    // NOLINT
		ZoneNameF("%s", label);

		usize first = state.starts.fetch_add(1, std::memory_order_relaxed);
		unsigned failed_takes = 0;
		while (true) {
			// 1
			// scripted jobs, round-robin from this thread's start
			// Take the job's try-lock, run exactly one item, release
			// Running one item at a time lets another thread interleave on other jobs and keeps the longest
			// job from pinning one thread when others are free.
			// `held` makes the job serial
			// `next` is only written under it
			bool worked = false;
			for (usize step = 0; step < scripted && !worked; ++step) {
				const usize index = (first + step) % scripted;
				const WaveJob& job = jobs[index];
				Claim& claim = state.claims[index];
				if (claim.next.load(std::memory_order_relaxed) >= job.items.size() ||
				    claim.held.exchange(1, std::memory_order_acquire) != 0) {
					continue;
				}
				const usize item = claim.next.load(std::memory_order_relaxed);
				if (item < job.items.size()) {
					run_item(job.items[item]);
					claim.next.store(item + 1, std::memory_order_relaxed);
					finishItem(state);
					worked = true;
					first = index + 1;
				}
				claim.held.store(0, std::memory_order_release);
			}

			// 2
			// no scripted item free
			// grab a batch of plain jobs with one fetch_add
			if (!worked) {
				const size_t index = state.next_plain.fetch_add(plain_batch, std::memory_order_relaxed);
				if (index < jobs.size()) {
					const size_t end = std::min(index + plain_batch, jobs.size());
					for (size_t plain = index; plain < end; ++plain) {
						run_item(jobs[plain].items.front());
					}
					finishItems(state, end - index);
					worked = true;
				}
			}

			// 3
			// nothing to take
			// either everything's done, or the only work left is a scripted item another thread is running
			// Spin politely and retry, yielding every 8th miss
			if (worked) {
				failed_takes = 0;
				continue;
			}
			if (state.remaining.load() == 0) {
				return;
			}

			// pause instead of spinning to leave units to the hyperthread
			for (int spin = 0; spin < 32; ++spin) {
				cpuRelax();
			}
			if ((++failed_takes & 7) == 0) {
				std::this_thread::yield();
			}
		}
	};

	// queue up to one helper per worker (never more than there are jobs), but respect the global cap so nested or
	// overlapping waves can't flood the pool queue with helpers that will find nothing to do
	const usize workers = ThreadPool::workerCount();
	const usize idle = ThreadPool::idleWorkers();
	const usize helpers = std::min(jobs.size(), workers);
	const usize queue_limit = workers * static_cast<usize>(worldParams().queued_helpers_per_worker);
	usize queued = 0;
	for (; queued < helpers; ++queued) {
		if (g_queued_helpers.fetch_add(1) >= queue_limit) {
			g_queued_helpers.fetch_sub(1);
			break;
		}
		ThreadPool::pushRaw([work] {
			g_queued_helpers.fetch_sub(1);
			work();
		});
	}

	{
		ZoneScopedN("Wait for workers");    // NOLINT

		// a pool worker can't wait for other pool jobs (they might be queued behind it), so it just works
		// Otherwise spin until a helper enters the loop or the grace period runs out; only in the second case does the caller run the
		// loop itself Once a helper is in, the caller stays out and just waits below
		if (queued == 0 || ThreadPool::onWorkerThread()) {
			work();
		} else {
			const auto deadline = std::chrono::steady_clock::now() +
			                      std::chrono::microseconds(idle != 0 ? worldParams().grace_idle : worldParams().grace_busy);
			unsigned spins = 0;
			while (run->remaining.load() != 0 && run->entered.load(std::memory_order_relaxed) == 0) {
				if (std::chrono::steady_clock::now() >= deadline) {
					work();
					break;
				}
				cpuRelax();
				if ((++spins & 63) == 0) {
					std::this_thread::yield();
				}
			}
		}

		// wait for every item, then for every thread to leave the loop: `jobs` and `run_item` live on our stack, and
		// a helper may still be between its last item and its exit
		for (usize remaining = run->remaining.load(); remaining != 0; remaining = run->remaining.load()) {
			run->remaining.wait(remaining);
		}

		for (int inside = run->inside.load(); inside != 0; inside = run->inside.load()) {
			run->inside.wait(inside);
		}
	}
}

}

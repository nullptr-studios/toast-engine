/**
 * @file thread_pool.hpp
 * @author Xein
 * @date 6 Nov 2025
 * @brief The engine's worker pool, with a normal queue and a low-priority queue
 * @ingroup api_time
 */

#pragma once

#include <atomic>
#include <cassert>
#include <condition_variable>
#include <functional>
#include <future>
#include <memory>
#include <queue>
#include <thread>
#include <toast/export.hpp>
#include <toast/lock_profiling.hpp>
#include <toast/types.hpp>
#include <type_traits>
#include <utility>
#include <vector>

namespace toast {

/**
 * @brief A fixed set of worker threads that run jobs pushed from anywhere
 *
 * The engine creates one at startup with one worker per hardware thread
 * (`std::thread::hardware_concurrency()`, at least 1) and every API here is
 * static, so you never hold a pointer to it.
 *
 * There are two FIFO queues. Normal jobs (push()) always go first. Low-priority
 * jobs (lpPush()) only run when the normal queue is empty, and at most half
 * the workers (at least one) run low-priority jobs at the same time, so a
 * flood of background work (asset imports, baking) can't starve frame work.
 *
 * If you push before the pool exists or after it's gone, the job runs inline
 * on your thread. Jobs aren't tagged with a module, so an extension must not leave
 * jobs queued when it unloads; the engine waits for both queues to drain in
 * Engine::shutdown(), but not on a single extension's hot reload.
 *
 * Every job runs inside a Tracy zone named `ThreadPool::job()`, and the
 * number of busy workers is plotted as `ThreadPool::active threads`.
 *
 * @code
 * auto future = toast::ThreadPool::push([path] { return loadHeightmap(path); });
 * // ... later, on the main thread
 * Heightmap map = future.get();
 * @endcode
 *
 * @threadsafe
 * @see @ref manual_time
 */
class TOAST_API ThreadPool {
public:
	/**
	 * @brief Creates the pool and its workers; the engine calls this once; asserts on a second call
	 * @return The owning pointer, destroying it waits for all jobs, then joins the workers
	 */
	static auto create() noexcept -> std::unique_ptr<ThreadPool>;

	/**
	 * @brief Queues @p job on the normal queue and returns its future
	 *
	 * An exception thrown by the job lands in the future, not on the worker
	 *
	 * @tparam T   Callable with no arguments
	 * @param job  The work
	 * @return A future for the job's result
	 * @threadsafe
	 */
	template<typename T>
	static auto push(T&& job) -> std::future<std::invoke_result_t<T>>;

	/**
	 * @brief Queues @p job on the normal queue with no future
	 *
	 * Cheaper than push() since there's no packaged_task. An exception thrown
	 * by the job escapes on the worker and terminates the process, so catch
	 * inside.
	 *
	 * @param job  The work
	 * @threadsafe
	 */
	static void pushRaw(std::move_only_function<void()>&& job);

	/**
	 * @brief Queues @p job on the low-priority queue and returns its future
	 * @tparam T   Callable with no arguments
	 * @param job  The work
	 * @return A future for the job's result
	 * @threadsafe
	 */
	template<typename T>
	static auto lpPush(T&& job) -> std::future<std::invoke_result_t<T>>;

	/**
	 * @brief Queues @p job on the low-priority queue with no future
	 * @param job  The work
	 * @threadsafe
	 */
	static void lpPushRaw(std::move_only_function<void()>&& job);

	/**
	 * @brief Stops the workers once both queues are empty and joins them
	 *
	 * Queued jobs still run first. Called by the destructor.
	 */
	void destroy();

	/**
	 * @brief Returns whether any job is queued or running
	 * @return True while busy
	 * @deprecated Polling this races with new pushes; use waitIdle()
	 */
	[[nodiscard]] [[deprecated("Use waitIdle() instead")]]
	auto busy() -> bool;

	/**
	 * @brief Blocks until both queues are empty and no job is running
	 *
	 * Main-thread (or other non-worker) only.
	 *
	 * @warning Calling it from inside a job is a misuse and deadlocks: the calling worker counts as a
	 *          running job, so the pool never becomes idle. It isn't guarded against; if a job needs to
	 *          wait for other work, have it push a continuation instead.
	 */
	void waitIdle();

	/**
	 * @brief Blocks until the low-priority queue is empty and none of its jobs is running
	 *
	 * Returns at once when called from a worker or with no pool
	 */
	static void waitLowPriorityIdle();

	/**
	 * @brief Returns the number of workers
	 * @return Worker count, or 0 with no pool
	 */
	static auto workerCount() -> usize;

	/**
	 * @brief Returns how many workers are currently waiting for work
	 *
	 * A hint for deciding whether splitting work is worth it; it can be stale
	 * by the time you act on it.
	 *
	 * @return Idle worker count
	 */
	[[nodiscard]]
	static auto idleWorkers() noexcept -> usize;

	/**
	 * @brief Returns true when called from one of the pool's workers
	 * @return Whether this thread is a worker
	 */
	[[nodiscard]]
	static auto onWorkerThread() noexcept -> bool;

	ThreadPool(ThreadPool&) = delete;
	ThreadPool(ThreadPool&&) = delete;
	auto operator=(const ThreadPool&) -> ThreadPool& = delete;
	auto operator=(ThreadPool&&) -> ThreadPool& = delete;

	/// Waits for every queued job, then stops and joins the workers
	~ThreadPool() {
		waitIdle();
		destroy();
	}

private:
	/// Spawns the workers
	ThreadPool();
	inline static ThreadPool* instance = nullptr;    ///< The pool the static API uses
	/**
	 * @brief Returns the instance; asserts if there is none
	 * @return The pool
	 */
	static auto get() noexcept -> ThreadPool&;

	/// A worker's main loop: wait, take one job, run it, report back
	void threadLoop();
	/**
	 * @brief Puts @p job on a queue and wakes one worker, or runs it inline with no pool
	 * @param job           The work
	 * @param low_priority  Which queue
	 */
	static void enqueue(std::move_only_function<void()>&& job, bool low_priority);
	/**
	 * @brief Returns whether a low-priority job may start now
	 * @return True if one is queued and fewer than half the workers run low-priority jobs
	 */
	[[nodiscard]]
	auto lowPriorityRunnable() const -> bool;

	/// Pool state, everything except the atomics is guarded by `queue_mutex`
	struct {
		std::atomic<int> active_jobs = 0;                               ///< Jobs running right now, both queues
		int active_low_jobs = 0;                                        ///< Low-priority jobs running right now
		std::queue<std::move_only_function<void()>> low_jobs;           ///< Low-priority queue
		std::atomic<int> idle_workers = 0;                              ///< Workers blocked waiting for work
		bool should_stop = false;                                       ///< Set by destroy()

		TOAST_LOCKABLE(std::mutex, queue_mutex, "Thread pool jobs");    ///< Guards the queues and counters
		ConditionVariable job_available;                                ///< Signalled when a job is queued
		ConditionVariable all_done;                                     ///< Signalled when the pool may have gone idle
		std::vector<std::jthread> workers;                              ///< The worker threads
		std::queue<std::move_only_function<void()>> jobs;               ///< Normal queue
	} m;                                                              ///< The pool's state
};

template<typename T>
auto ThreadPool::push(T&& job) -> std::future<std::invoke_result_t<T>> {
	using result_t = std::invoke_result_t<T>;

	std::packaged_task<result_t()> task(std::forward<T>(job));
	auto future = task.get_future();
	enqueue([task = std::move(task)]() mutable { task(); }, false);
	return future;
}

template<typename T>
auto ThreadPool::lpPush(T&& job) -> std::future<std::invoke_result_t<T>> {
	using result_t = std::invoke_result_t<T>;

	std::packaged_task<result_t()> task(std::forward<T>(job));
	auto future = task.get_future();
	enqueue([task = std::move(task)]() mutable { task(); }, true);
	return future;
}

}

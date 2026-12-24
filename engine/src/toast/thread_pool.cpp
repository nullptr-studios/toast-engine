/**
 * @file thread_pool.cpp
 * @ingroup api_time
 */

#include "thread_pool.hpp"

#include <tracy/Tracy.hpp>

namespace toast {

ThreadPool::ThreadPool() {
	usize hardware_thread_count = std::max<usize>(std::thread::hardware_concurrency(), 1);
	// usize target_thread_num = hardware_thread_count > 4 ? hardware_thread_count - 4 : 1;
	usize target_thread_num = hardware_thread_count;
	for (usize i = 0; i < target_thread_num; ++i) {
		m.workers.emplace_back(&ThreadPool::threadLoop, this);
	}
	TOAST_INFO("ThreadPool", "Created thread pool with {0} workers", target_thread_num);
}

void ThreadPool::pushRaw(std::move_only_function<void()>&& job) {
	enqueue(std::move(job), false);
}

void ThreadPool::lpPushRaw(std::move_only_function<void()>&& job) {
	enqueue(std::move(job), true);
}

auto ThreadPool::lowPriorityRunnable() const -> bool {
	const int limit = static_cast<int>(std::max<usize>(m.workers.size() / 2, 1));
	return !m.low_jobs.empty() && m.active_low_jobs < limit;
}

void ThreadPool::enqueue(std::move_only_function<void()>&& job, bool low_priority) {
	if (instance == nullptr) {
		job();
		return;
	}
	auto& o = get();

	{
		std::unique_lock lock(o.m.queue_mutex);
		(low_priority ? o.m.low_jobs : o.m.jobs).emplace(std::move(job));
	}

	o.m.job_available.notify_one();
}

void ThreadPool::destroy() {
	{
		std::unique_lock lock(m.queue_mutex);
		m.should_stop = true;
	}

	m.job_available.notify_all();
	for (auto& worker : m.workers) {
		if (worker.joinable()) {
			worker.join();
		}
	}

	m.workers.clear();
	if (instance == this) {
		instance = nullptr;
	}
	TOAST_INFO("ThreadPool", "Destroyed thread pool");
}

auto ThreadPool::busy() -> bool {
	std::unique_lock lock(m.queue_mutex);
	return !m.jobs.empty() || !m.low_jobs.empty() || m.active_jobs > 0;
}

void ThreadPool::waitIdle() {
	std::unique_lock lock(m.queue_mutex);
	m.all_done.wait(lock, [this] { return m.jobs.empty() && m.low_jobs.empty() && m.active_jobs == 0; });
}

namespace _detail {
/// Set to true at the top of threadLoop(), so onWorkerThread() can tell workers apart
static thread_local bool t_thread_pool_worker = false;
}

using namespace _detail;

void ThreadPool::waitLowPriorityIdle() {
	if (!instance || onWorkerThread()) {
		return;
	}
	std::unique_lock lock(instance->m.queue_mutex);
	instance->m.all_done.wait(lock, [] { return instance->m.low_jobs.empty() && instance->m.active_low_jobs == 0; });
}

auto ThreadPool::onWorkerThread() noexcept -> bool {
	return t_thread_pool_worker;
}

auto ThreadPool::workerCount() -> usize {
	return instance ? instance->m.workers.size() : 0;
}

auto ThreadPool::idleWorkers() noexcept -> usize {
	return instance ? static_cast<usize>(std::max(0, instance->m.idle_workers.load(std::memory_order_acquire))) : 0;
}

void ThreadPool::threadLoop() {
	t_thread_pool_worker = true;
	static std::atomic<int> worker_id = 0;
	thread_local static std::string name = std::format("ThreadPool::worker-{}", worker_id++);
#ifdef TRACY_ENABLE
	tracy::SetThreadName(name.c_str());
#endif

	// Each pass:
	// - sleep until there's something this worker may run
	// - take exactly one job under the lock
	// - run it without the lock
	// - update the counters and wake whoever waits on them
	//
	// Normal jobs always win:
	// a low-priority job is only taken when the normal queue is empty and fewer than half
	// the workers are already on low-priority work
	//
	// On stop, workers keep draining until both queues are empty, so destroy() never drops queued work
	while (true) {
		std::move_only_function<void()> job;
		bool is_low = false;

		{
			std::unique_lock lock(m.queue_mutex);
			// track idle workers
			m.idle_workers.fetch_add(1, std::memory_order_release);
			m.job_available.wait(lock, [this] { return !m.jobs.empty() || lowPriorityRunnable() || m.should_stop; });
			m.idle_workers.fetch_sub(1, std::memory_order_release);
			if (m.should_stop && m.jobs.empty() && m.low_jobs.empty()) {
				return;
			}
			// move out of queue rather than copy; normal jobs take precedence
			if (!m.jobs.empty()) {
				job = std::move(m.jobs.front());
				m.jobs.pop();
			} else {
				job = std::move(m.low_jobs.front());
				m.low_jobs.pop();
				is_low = true;
				++m.active_low_jobs;
			}
			int active = ++m.active_jobs;
			TracyPlot("ThreadPool::active threads", static_cast<i64>(active));
		}

		{
			ZoneScopedN("ThreadPool::job()");
			job();
		}

		// Bookkeeping after the job
		// A finished low-priority job frees a low-priority slot, so wake a sleeper if more
		// are queued (they may have been held back by the half-the-workers limit)
		// all_done is broadcast both for waitLowPriorityIdle() and for waitIdle()
		{
			std::unique_lock lock(m.queue_mutex);
			int active = --m.active_jobs;
			TracyPlot("ThreadPool::active threads", static_cast<i64>(active));
			if (is_low) {
				--m.active_low_jobs;
				if (!m.low_jobs.empty()) {
					m.job_available.notify_one();
				} else if (m.active_low_jobs == 0) {
					m.all_done.notify_all();
				}
			}
			if (active == 0 && m.jobs.empty() && m.low_jobs.empty()) {
				m.all_done.notify_all();
			}
		}
	}
}

auto ThreadPool::create() noexcept -> std::unique_ptr<ThreadPool> {
	assert(not instance && "ThreadPool already exists");
	instance = new ThreadPool;
	return std::unique_ptr<ThreadPool>(instance);
}

auto ThreadPool::get() noexcept -> ThreadPool& {
	assert(instance && "ThreadPool doesn't exist");
	return *instance;
}

}

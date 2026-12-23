/**
 * @file wave_executor.hpp
 * @author Xein
 * @date 6 Oct 2026
 * @brief Runs a list of jobs on the thread pool, with the calling thread helping
 * @ingroup api_ticking
 */

#pragma once

#include <cstddef>
#include <memory>
#include <toast/export.hpp>
#include <toast/types.hpp>
#include <type_traits>
#include <vector>

namespace toast::_detail {

/**
 * @brief A unit of work in a wave: item indices that must run serially, in order, on one thread at a time
 *
 * A job with interpreters is "scripted": its items share Lua interpreters, so only one thread may work on it at a
 * time. A job without interpreters is "plain" and has exactly one item.
 */
struct WaveJob {
	std::vector<usize> items;           ///< Indices into the caller's item list, run in this order
	std::vector<usize> interpreters;    ///< Lua interpreters the items use; empty for plain jobs
};

/**
 * @brief Non-owning, type-erased reference to a callable taking an item index, two pointers, no allocation
 *
 * Like a `function_ref`: the callable must outlive every call, which runJobs() guarantees by not returning until
 * every worker has left.
 */
class ItemRunner {
public:
	/**
	 * @brief Refers to `callable` without copying it
	 * @tparam Callable Anything callable as `void(usize)`
	 * @param callable  The callable; must outlive the runner
	 */
	template<typename Callable>
	  requires(!std::is_same_v<std::remove_cvref_t<Callable>, ItemRunner>)
	ItemRunner(Callable& callable) noexcept    // NOLINT(google-explicit-constructor)
	    : m_object(const_cast<std::remove_const_t<Callable>*>(std::addressof(callable))),
	      m_invoke([](void* object, usize item) { (*static_cast<Callable*>(object))(item); }) { }

	/**
	 * @brief Calls the referenced callable
	 * @param item The item index
	 */
	void operator()(usize item) const { m_invoke(m_object, item); }

private:
	void* m_object;                    ///< The callable
	void (*m_invoke)(void*, usize);    ///< Trampoline that casts m_object back and calls it
};

/// Options for runJobs()
struct ExecuteOptions {
	/**
	 * @brief Run workers inside a LuaState::NonBlockingScope
	 *
	 * True for tick waves: a worker that finds an interpreter busy moves on instead of waiting. Loader and lifecycle
	 * callers set it to false because their items must run to completion on the interpreter they picked.
	 */
	bool non_blocking = true;
	const char* label = "Wave worker";    ///< Profiler zone name for worker loops
};

/**
 * @brief Runs every job and returns when all items are done
 *
 * Helpers are queued on the thread pool (at most one per worker, capped by `world.scheduler.queued_helpers` per
 * worker across all running waves). Each helper loops: claim the next item of a scripted job nobody else is in,
 * else grab a batch of up to 32 plain jobs, else spin briefly and retry until the remaining count hits zero.
 *
 * The caller then waits for a helper to start, up to a grace period (`world.scheduler.grace_idle`, 2000 µs, when
 * some workers are idle; `world.scheduler.grace_busy`, 150 µs, when all are busy). If one starts in time the caller
 * only waits for the wave to finish; if none does, the caller runs the loop itself. On a pool worker, or when no
 * helper could be queued, it runs everything itself straight away.
 *
 * @param jobs       The jobs; scripted jobs (non-empty interpreters) must come first
 * @param item_count Total number of items across all jobs
 * @param run_item   Called once per item index, from any thread
 * @param options    Blocking mode and profiler label
 * @threadsafe
 */
TOAST_API void
    runJobs(const std::vector<WaveJob>& jobs, usize item_count, ItemRunner run_item, const ExecuteOptions& options = {});

}

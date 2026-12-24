/**
 * @file script_dispatch.hpp
 * @author Xein
 * @date 5 Oct 2026
 * @brief The queue for script calls that couldn't run immediately because another thread held the interpreter
 * @ingroup api_scripting
 */

#pragma once

#include <cstddef>
#include <functional>
#include <toast/export.hpp>
#include <toast/types.hpp>

namespace scripting {

/**
 * @brief Deferred delivery of cross-interpreter script calls
 *
 * During a parallel wave each worker owns one interpreter. If a script on interpreter 2 calls a function on a
 * node whose scripts live on interpreter 5, and another worker holds 5, the caller can't wait for it: two
 * workers waiting on each other's interpreter would deadlock. So the call is queued here and the tick
 * scheduler delivers it after the wave, via deliver(). The caller gets nil back for that call.
 *
 * If the call has to happen at once, declare it with `self:interactsWith(other)`; the scheduler then puts
 * both nodes on the same job so the interpreter is free.
 *
 * deliver() runs after every wave, after each lifecycle level, and twice per engine frame (before and after
 * the node tick).
 * @threadsafe Every function takes its own lock.
 */
class TOAST_API ScriptDispatch {
public:
	/**
	 * @brief Queues work that has to run while holding interpreter `vm_index`
	 * @param vm_index Interpreter the job needs
	 * @param job Work to run, called with that interpreter locked; empty functions are ignored
	 */
	static void enqueue(usize vm_index, std::move_only_function<void()> job);

	/**
	 * @brief Says whether a call to `vm_index` has to queue to keep ordering
	 *
	 * True when jobs for that interpreter are already waiting and this thread holds a different interpreter.
	 * Queuing behind them keeps calls to one node in the order they were made.
	 * @param vm_index Target interpreter
	 * @return true if the caller must enqueue() instead of locking
	 */
	[[nodiscard]]
	static auto mustQueue(usize vm_index) noexcept -> bool;

	/// @return How many jobs are queued right now (a snapshot; it can change as soon as it returns)
	[[nodiscard]]
	static auto pending() noexcept -> usize;

	/**
	 * @brief Runs queued jobs until the queue is empty or `max_rounds` batches have run
	 *
	 * Jobs can queue more jobs, hence the rounds. A batch of at least `scripting.parallel.min_batch` (8) jobs
	 * is split by interpreter and spread over the thread pool; smaller batches run inline.
	 * Does nothing when called from a thread that owns an interpreter, or re-entrantly.
	 * @param max_rounds Upper bound on batches, 4 by default; what's left waits for the next call
	 * @return Number of jobs that ran
	 */
	static auto deliver(int max_rounds = 4) -> usize;

	/// Drops every queued job without running it, the engine calls it on shutdown once the node owners are gone
	static void clear() noexcept;
};

}

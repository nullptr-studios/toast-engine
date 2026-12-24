/**
 * @file defer.hpp
 * @author Dante Harper
 * @date 30 Sep 26
 * @brief toast::defer(), for running a function on the main thread at the next event dispatch
 * @ingroup api_events
 */

#pragma once

#include <functional>
#include <toast/events/event.hpp>
#include <toast/export.hpp>

namespace toast {

namespace _detail {

/// The event toast::defer() sends, the engine's own Listener calls `cb` when it arrives
struct TOAST_API Defer : event::Event<Defer> {
	/// Function to run on the main thread
	std::function<void()> cb;

	/**
	 * @brief Takes ownership of the function
	 * @param fn Function to run on the main thread
	 */
	explicit Defer(std::function<void()>&& fn) : cb(std::move(fn)) { }
};

}

/**
 * @brief Runs `fn` on the main thread during the next event::pollEvents()
 *
 * It's just an event, so it inherits the event rules: call it from any
 * thread, it runs at the start of the next frame (or later this frame if
 * you're not inside a dispatch yet), and deferred calls run in the order you
 * queued them relative to other events. Calling defer() from inside a
 * deferred function runs the new one next frame.
 *
 * Use it to get back onto the main thread from a job, or to postpone work
 * that can't happen in the middle of a tick, like removing a node while the
 * tree is being walked.
 *
 * @code
 * toast::ThreadPool::pushRaw([uid] {
 *     auto mesh = buildMesh(uid);              // worker thread
 *     toast::defer([uid, mesh] {
 *         applyMesh(uid, mesh);                // main thread
 *     });
 * });
 * @endcode
 *
 * @param fn Function to run, captures are copied into the event
 * @threadsafe
 * @see @ref manual_events
 */
inline void defer(std::function<void()> fn) {
	event::send<_detail::Defer>(std::move(fn));
}

}

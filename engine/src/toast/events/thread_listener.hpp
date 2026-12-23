/**
 * @file thread_listener.hpp
 * @author Dante and Xein
 * @date 15/03/26
 * @brief event::ThreadListener, for receiving events on a thread of your own
 * @ingroup api_events
 */

#pragma once

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <toast/events/listener.hpp>
#include <vector>

namespace event {

/**
 * @brief Collects events on the main thread and replays them on the thread that calls pollEvents()
 *
 * For a render thread, an audio thread or a network thread that wants to
 * react to events without locking against the main thread. For each event
 * type you subscribe to, it registers one hidden callback with the global
 * dispatch at priority 0. That callback copies the event into a private queue
 * and never consumes it. Your callbacks run later, on your thread, when you
 * call ThreadListener::pollEvents().
 *
 * Because the receiver sits at priority 0, a main-thread Listener with a
 * higher priority that consumes the event stops it before it gets copied.
 *
 * @code
 * class AudioThread {
 *     event::ThreadListener m_events;
 *
 *     void run() {
 *         m_events.subscribe<PlaySound>([this](PlaySound& e) { start(e.clip); });
 *         while (m_running) {
 *             m_events.pollEvents();    // PlaySound callbacks run here, on this thread
 *             mix();
 *         }
 *     }
 * };
 * @endcode
 *
 * @note Events it receives must be copy constructible.
 * @note subscribe(), unsubscribe(), clear() and pollEvents() all touch the
 *       callback table without a lock. Call them from the owning thread only.
 * @see Listener, @ref manual_events
 */
class TOAST_API ThreadListener {
	/// Callback with the event type erased; the subscribe() wrapper casts back
	using callback_t = std::move_only_function<bool(_detail::IEvent&)>;

	/// One of your callbacks
	struct Handle {
		const _detail::EventInfo* info;    ///< Event type it's for
		std::string name;                  ///< Label for unsubscribe()
		callback_t callback;               ///< Your callable, wrapped
	};

	/// A copied event waiting for pollEvents()
	struct Queued {
		const _detail::EventInfo* info;            ///< Its type, to match against Handle::info
		std::unique_ptr<_detail::IEvent> event;    ///< The copy
	};

	/// The hidden main-thread subscription for one event type
	struct Receiver {
		_detail::EventInfo* info;                   ///< Event type
		_detail::CallbackMap::iterator iterator;    ///< Its place in the global list, for unsubscribing
	};

	struct {
		std::vector<Queued> event_queue;                        ///< Events copied since the last pollEvents()
		std::mutex queue_mutex;                                 ///< Guards `event_queue`; the main thread pushes, the owner swaps
		std::vector<Receiver> receivers;                        ///< One per event type subscribed
		std::multimap<i8, Handle, std::greater<>> callbacks;    ///< Your callbacks, highest priority first
		std::atomic<bool>* enabled;                             ///< Shared with the wrappers; freed through deferDelete()
	} m;                                                      ///< Member storage

public:
	/// Creates an enabled thread listener
	ThreadListener();
	/**
	 * @brief Creates a thread listener that starts enabled or disabled
	 * @param state `false` to have the receivers ignore events until enabled(true)
	 */
	explicit ThreadListener(bool state);
	/// Removes the receivers and drops anything still queued
	~ThreadListener();

	ThreadListener(const ThreadListener&) = delete;
	auto operator=(const ThreadListener&) -> ThreadListener& = delete;

	/// Removes every callback and receiver and drops the queue, the enabled state is kept
	void clear();

	/**
	 * @brief Removes your callbacks for `TEvent` with this label
	 *
	 * The receiver stays registered, so events of that type are still copied
	 * and queued; they're just dropped by pollEvents() if nothing matches.
	 *
	 * @tparam TEvent Event type
	 * @param name    Label given to subscribe()
	 */
	template<typename TEvent>
	void unsubscribe(std::string_view name) noexcept;

	/**
	 * @brief Subscribes to `TEvent` with a label; the callback runs in this object's pollEvents()
	 * @tparam TEvent  Event type, must be copy constructible
	 * @tparam F       Any EventCallback shape, returning `true` stops lower priorities on this listener only
	 * @param name     Label for unsubscribe()
	 * @param callback Moved into the subscription
	 * @param priority Higher runs first, default 0; only orders callbacks within this listener
	 */
	template<typename TEvent, EventCallback<TEvent&> F>
	void subscribe(std::string name, F&& callback, i8 priority = 0) noexcept;

	/**
	 * @brief Subscribes to `TEvent` without a label (stored as "unnamed")
	 * @tparam TEvent  Event type, must be copy constructible
	 * @tparam F       Any EventCallback shape
	 * @param callback Moved into the subscription
	 * @param priority Higher runs first, default 0
	 */
	template<typename TEvent, EventCallback<TEvent&> F>
	void subscribe(F&& callback, i8 priority = 0) noexcept;

	/**
	 * @brief Switches receiving and running on or off
	 *
	 * While off, the receivers don't copy events, so nothing piles up.
	 *
	 * @param state `true` to enable
	 * @threadsafe
	 */
	void enabled(bool state);

	/**
	 * @return Whether events are being received
	 * @threadsafe
	 */
	[[nodiscard]]
	auto enabled() const -> bool;

	/**
	 * @brief Runs your callbacks for everything queued since the last call, in arrival order
	 *
	 * Call it regularly from the thread that owns this listener. Events
	 * arrive only after the main thread's event::pollEvents() has dispatched
	 * them, so there's always at least that much delay.
	 */
	void pollEvents();

private:
	/**
	 * @brief Registers the hidden receiver for `TEvent` if it isn't there yet
	 * @tparam TEvent Event type
	 */
	template<typename TEvent>
	void listen() noexcept;

	/**
	 * @brief Queues a copied event, called by the receivers on the main thread
	 * @param info  Event type
	 * @param event The copy; ownership moves to the queue
	 */
	void push(const _detail::EventInfo* info, std::unique_ptr<_detail::IEvent> event);
};

}

#include <toast/events/thread_listener.inl>

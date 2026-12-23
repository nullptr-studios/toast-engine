/**
 * @file listener.hpp
 * @author Dante and Xein
 * @date 15/03/26
 * @brief event::Listener, the object that owns your event subscriptions
 * @ingroup api_events
 */

#pragma once

#include <atomic>
#include <string>
#include <string_view>
#include <toast/events/event.hpp>
#include <vector>

namespace event {

/**
 * @brief The callback shapes subscribe() accepts
 *
 * Any of `bool(T&)`, `void(T&)`, `bool()` or `void()`. Return `true` to
 * consume the event so lower-priority callbacks don't see it; the `void`
 * forms never consume.
 *
 * @tparam F      Callable type
 * @tparam TEvent Event type (passed as `TEvent&` by subscribe())
 */
template<typename F, typename TEvent>
concept EventCallback = std::is_invocable_r_v<bool, F, TEvent&> ||    // bool(T&)
                        std::is_invocable_r_v<void, F, TEvent&> ||    // void(T&)
                        std::is_invocable_r_v<bool, F> ||             // bool()
                        std::is_invocable_r_v<void, F>;               // void()

/**
 * @brief Owns a set of event subscriptions and removes them all when destroyed
 *
 * Keep one as a member of whatever should react to events: a node, a layer,
 * an extension. Callbacks run on the main thread, inside event::pollEvents(),
 * so they can touch the world freely. If the code that should react lives on
 * another thread, use ThreadListener.
 *
 * Destroying a Listener from inside one of its own callbacks is safe: the
 * callbacks are switched off at once and their memory is freed after the
 * dispatch finishes.
 *
 * @code
 * class Door : public toast::Node3D {
 *     event::Listener m_events;
 *
 * public:
 *     void begin() {
 *         m_events.subscribe<KeyPicked>([this](KeyPicked& e) {
 *             if (e.door != uid()) {
 *                 return false;          // not ours, let others see it
 *             }
 *             open();
 *             return true;               // consumed
 *         }, 10);                        // runs before priority 0 listeners
 *     }
 * };
 * @endcode
 *
 * @note Not movable or copyable: callbacks capture a pointer to its enabled flag.
 * @see ThreadListener, @ref manual_events
 */
class TOAST_API Listener {
	/// One subscription made through this listener
	struct Handle {
		_detail::EventInfo* info;                   ///< Subscriber list it lives in
		std::string name;                           ///< Label for unsubscribe(); "unnamed" when none was given
		_detail::CallbackMap::iterator iterator;    ///< Position in `info->callbacks`
	};

	struct {
		std::vector<Handle> callbacks;    ///< Every live subscription
		std::atomic<bool>*
		    enabled;    ///< Shared with the callbacks; heap-allocated so it outlives the listener until the dispatch ends
	} m;              ///< Member storage

public:
	/// Creates an enabled listener
	Listener();
	/**
	 * @brief Creates a listener that starts enabled or disabled
	 * @param state `false` to subscribe now and switch the callbacks on later with enabled()
	 */
	explicit Listener(bool state);
	/// Unsubscribes everything, safe from inside one of its own callbacks
	~Listener();

	Listener(const Listener&) = delete;
	auto operator=(const Listener&) -> Listener& = delete;

	/**
	 * @brief Removes every subscription to `TEvent` made with this label
	 *
	 * If you call this from inside a dispatch of the same event type, the
	 * removed callback may still run once for the event that is being
	 * delivered right now: notify() walks a snapshot of the list.
	 *
	 * @tparam TEvent Event type
	 * @param name    Label passed to subscribe(); "unnamed" removes all unlabelled ones
	 * @mainthread
	 */
	template<typename TEvent>
	void unsubscribe(std::string_view name) noexcept;

	/**
	 * @brief Subscribes to `TEvent` with a label you can unsubscribe by later
	 *
	 * @tparam TEvent  Event type
	 * @tparam F       Any EventCallback shape
	 * @param name     Label for unsubscribe(), labels don't have to be unique
	 * @param callback Moved into the subscription
	 * @param priority Higher runs first, default 0; equal priorities run in subscription order
	 * @threadsafe The subscription itself is; the callback always runs on the main thread.
	 */
	template<typename TEvent, EventCallback<TEvent&> F>
	void subscribe(std::string name, F&& callback, i8 priority = 0) noexcept;

	/**
	 * @brief Subscribes to `TEvent` without a label (it's stored as "unnamed")
	 *
	 * @code
	 * listener.subscribe<event::ExitApplication>([] { saveGame(); });
	 * @endcode
	 *
	 * @tparam TEvent  Event type
	 * @tparam F       Any EventCallback shape
	 * @param callback Moved into the subscription
	 * @param priority Higher runs first, default 0
	 */
	template<typename TEvent, EventCallback<TEvent&> F>
	void subscribe(F&& callback, i8 priority = 0) noexcept;

	/**
	 * @brief Switches all of this listener's callbacks on or off without unsubscribing
	 *
	 * A disabled callback acts as if it returned `false`, so the event keeps
	 * going to lower priorities.
	 *
	 * @param state `true` to enable
	 * @threadsafe
	 */
	void enabled(bool state);

	/**
	 * @return Whether the callbacks currently run
	 * @threadsafe
	 */
	[[nodiscard]]
	auto enabled() const -> bool;

private:
	/**
	 * @brief Non-template body of unsubscribe()
	 * @param info Subscriber list of the event type
	 * @param name Label to remove
	 */
	void unsubscribeImpl(const _detail::EventInfo* info, std::string_view name) noexcept;
};

}

#include <toast/events/listener.inl>

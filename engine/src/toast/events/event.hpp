/**
 * @file event.hpp
 * @author Dante and Xein
 * @date 15/03/26
 * @brief Typed, queued events: Event<T>, event::send() and event::pollEvents()
 *
 * An event is a plain struct that derives from `Event<Self>`. Anyone can
 * queue one with event::send() from any thread; the main thread delivers the
 * whole queue once per frame in event::pollEvents(), in priority order, to the
 * callbacks registered through a Listener or ThreadListener.
 *
 * Event types are keyed by `typeid(T).name()`, not by address, so the same
 * struct declared in a header shared by two extensions lands in the same
 * subscriber list even though each DLL has its own copy of the template.
 *
 * @ingroup api_events
 * @see @ref manual_events
 */

#pragma once

#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/types.hpp>
#include <type_traits>
#include <typeinfo>
#include <vector>

/// Typed events, their listeners and the per-frame dispatch
namespace event {

/**
 * @brief Delivers every event queued since the last call
 *
 * The engine calls this once per frame in Engine::tick(), right after the
 * window has pumped its OS events and before the extensions' earlyTick(). It
 * swaps the two queue buffers first, so an event sent from inside a callback
 * goes into the other buffer and is delivered on the next call, not this one.
 *
 * Each event is handed to its type's callbacks from highest priority to
 * lowest, and stops at the first callback that returns `true`. After
 * dispatch the event object is destroyed and its memory goes back to the
 * pool.
 *
 * Calling it from inside a callback is allowed (the extension manager does it
 * to push progress events while it builds). A nested call doesn't swap
 * buffers; it drains whatever has been sent since the outer call began.
 *
 * The `events.dispatch.slow_warning` and `events.dispatch.log` parameters in
 * EventParams turn on per-event timing here.
 *
 * @mainthread
 * @see @ref manual_events
 */
TOAST_API void pollEvents() noexcept;

/// Internals shared between the templates and event.cpp, not for extensions
namespace _detail {

/**
 * @brief Type-erased base of every event, so the queue can hold any of them
 *
 * Extensions never derive from this directly; derive from Event<T>.
 */
struct TOAST_API IEvent {
	virtual ~IEvent() = default;

	/// @return Mangled type name of the event, as used for logging (`struct Foo` on MSVC)
	[[nodiscard]]
	virtual auto eventName() const noexcept -> std::string_view = 0;

private:
	/// Only pollEvents() may deliver an event
	friend TOAST_API void event::pollEvents() noexcept;
	/// Runs the callbacks registered for the concrete type
	virtual void notify() noexcept = 0;
};

/**
 * @brief One registered callback, with the type erased
 *
 * `function` points at a heap-allocated `Event<T>::callback_t`; `destroy`
 * knows how to delete it. Kept as a raw pair so EventInfo can live in a
 * non-template registry.
 */
struct Callback {
	void* function = nullptr;            ///< Heap-allocated `callback_t` of the event type
	void (*destroy)(void*) = nullptr;    ///< Deletes `function` with the right type
};

/// Callbacks of one event type, ordered from highest priority to lowest; equal priorities keep insertion order
using CallbackMap = std::multimap<i8, Callback, std::greater<>>;

/**
 * @brief Subscriber list for one event type, shared by every module
 *
 * Lives in the registry in event.cpp, which is never freed, so references
 * to it stay valid for the life of the process.
 */
struct EventInfo {
	std::mutex mutex;                 ///< Guards `callbacks`, `processing` and `cached`
	CallbackMap callbacks;            ///< Every subscription, by priority
	std::vector<void*> processing;    ///< Flattened copy of `callbacks` that notify() walks without the lock
	bool cached = false;              ///< `processing` matches `callbacks`; cleared on every (un)subscribe
	std::string name;                 ///< Type name this entry was registered under
};

/**
 * @brief Returns the subscriber list for a type name, creating it on first use
 * @param type_name Value of typeName<T>()
 * @return A reference that stays valid until the process exits
 * @threadsafe
 */
TOAST_API auto eventInfo(std::string_view type_name) noexcept -> EventInfo&;

/**
 * @brief Removes one callback and frees it, or queues the free if a dispatch is running
 * @param info Subscriber list the iterator belongs to
 * @param it   Iterator returned when the callback was subscribed
 * @threadsafe Takes `info.mutex`.
 */
TOAST_API void unsubscribe(EventInfo& info, CallbackMap::iterator it) noexcept;

/**
 * @brief Destroys `p` now, or after the current dispatch if one is running on any thread
 *
 * A callback that is running might own the object being destroyed (a
 * Listener deleting itself from inside its own callback, say), so while
 * pollEvents() is active the delete waits for the next flush. During an
 * extension unload (UnloadScope) it always runs immediately, because the
 * code that would run it later is about to disappear.
 *
 * @param p       Object to destroy
 * @param destroy Function that destroys it
 * @threadsafe
 */
TOAST_API void deferDelete(void* p, void (*destroy)(void*)) noexcept;

/**
 * @brief Allocates room for one event in the current queue buffer and queues it
 *
 * The caller must hold queueMutex() and placement-new the event into the
 * returned memory before releasing it.
 *
 * @param size  `sizeof` the event
 * @param align `alignof` the event
 * @return Memory owned by the queue buffer; freed after the event is dispatched
 */
TOAST_API auto allocate(usize size, usize align) noexcept -> void*;

/// @return The mutex that guards both queue buffers and the active buffer index
TOAST_API auto queueMutex() noexcept -> std::mutex&;

/**
 * @brief Returns the key an event type is registered under
 * @tparam T Event type
 * @return `typeid(T).name()`, compiler-specific, so an extension built with a different compiler won't share events (the ABI tag
 * stops that from loading anyway)
 */
template<typename T>
auto typeName() noexcept -> std::string_view {
	return typeid(T).name();
}

}

/**
 * @brief Queues an event of type `T`, built from `args`, for the next pollEvents()
 *
 * The event is constructed in place in a pooled buffer under the queue
 * mutex, so this is cheap and safe from any thread. Nothing runs until the
 * main thread next calls pollEvents(); if you're already inside a callback,
 * that's the next frame.
 *
 * @code
 * struct PlayerDied : event::Event<PlayerDied> {
 *     toast::UID player;
 *     explicit PlayerDied(toast::UID p) : player(p) { }
 * };
 *
 * event::send<PlayerDied>(uid);
 * @endcode
 *
 * @tparam T    Event type, derived from Event<T>
 * @tparam Args Constructor argument types, a `static_assert` fires if T can't be built from them
 * @param args  Forwarded to T's constructor
 * @threadsafe
 * @see @ref manual_events
 */
template<typename T, typename... Args>
  requires std::is_base_of_v<_detail::IEvent, T>
void send(Args&&... args) noexcept;

/**
 * @brief Tells you whether anything is subscribed to `T` right now
 *
 * Use it to skip building an expensive event nobody listens to. ThreadListener
 * subscriptions count, and so do disabled listeners.
 *
 * @tparam T Event type
 * @return `true` if at least one callback is registered
 * @threadsafe
 */
template<typename T>
  requires std::is_base_of_v<_detail::IEvent, T>
auto hasSubscribers() noexcept -> bool;

/**
 * @brief Base class for an event type, using CRTP
 *
 * Derive your event from `Event<YourEvent>` and give it whatever fields and
 * constructors you like. The constructor of Event itself is private and
 * befriends `T`, so `struct A : Event<B>` won't compile, which catches the
 * classic copy-paste mistake.
 *
 * Events that a ThreadListener receives are copied, so they must be copy
 * constructible. Everything else only needs to be constructible from the
 * arguments you pass to send().
 *
 * @code
 * struct ScoreChanged : event::Event<ScoreChanged> {
 *     i32 score = 0;
 *     explicit ScoreChanged(i32 s) : score(s) { }
 * };
 *
 * event::Listener listener;
 * listener.subscribe<ScoreChanged>([](ScoreChanged& e) { TOAST_INFO("Game", "score {}", e.score); });
 * event::send<ScoreChanged>(120);
 * @endcode
 *
 * @tparam T The event type itself
 * @see @ref manual_events
 */
template<typename T>
struct Event : _detail::IEvent {
	/// Listener registers callbacks through subscribe()
	friend class Listener;
	/// ThreadListener registers its receiver through subscribe()
	friend class ThreadListener;
	/// Only the derived event can construct its base
	friend T;

	/// Stored callback type, return `true` to consume the event and stop lower priorities
	using callback_t = std::move_only_function<bool(T&)>;

	/// @return Mangled name of `T`, the same string the registry uses as its key
	[[nodiscard]]
	auto eventName() const noexcept -> std::string_view override {
		return _detail::typeName<T>();
	}

	/**
	 * @brief Subscriber list for `T`, looked up once per module and cached in a function-local static
	 * @return The shared EventInfo; valid for the life of the process
	 * @threadsafe
	 */
	static auto info() noexcept -> _detail::EventInfo&;

private:
	Event() = default;

	/**
	 * @brief Adds a callback for `T` at a priority
	 * @param priority Higher runs first, range is that of i8, -128 to 127
	 * @param callback Moved onto the heap and owned by the subscriber list
	 * @return Iterator to pass to _detail::unsubscribe()
	 * @threadsafe Takes `info().mutex`.
	 */
	static auto subscribe(i8 priority, callback_t&& callback) noexcept -> _detail::CallbackMap::iterator;

	/// Runs the callbacks for `T` in priority order until one returns `true`
	void notify() noexcept override;
};

}

#include <toast/events/event.inl>

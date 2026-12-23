/**
 * @file event.inl
 * @brief Template bodies for Event<T>, event::send() and event::hasSubscribers()
 *
 * Included at the bottom of event.hpp; don't include it on its own.
 *
 * @ingroup api_events
 */

#pragma once

#include <cassert>
#include <new>
#include <toast/events/event.hpp>
#include <tracy/Tracy.hpp>

namespace event {

template<typename T>
auto Event<T>::info() noexcept -> _detail::EventInfo& {
	static _detail::EventInfo& cached = _detail::eventInfo(_detail::typeName<T>());
	return cached;
}

template<typename T>
auto Event<T>::subscribe(i8 priority, callback_t&& callback) noexcept -> _detail::CallbackMap::iterator {
	auto& g = info();
	_detail::Callback cb {
	  .function = new callback_t(std::move(callback)),
	  .destroy = [](void* p) { delete static_cast<callback_t*>(p); },
	};
	std::scoped_lock _(g.mutex);
	g.cached = false;
	return g.callbacks.emplace(priority, cb);
}

template<typename T>
void Event<T>::notify() noexcept {
	ZoneScoped;

	auto& g = info();
	// rebuild the flat callback list only when someone (un)subscribed since the last dispatch, then walk
	// it without the lock so callbacks can subscribe and unsubscribe freely. A callback removed mid-walk
	// still sits in `processing`; its memory survives because deferDelete() waits for the dispatch to end
	{
		std::scoped_lock _(g.mutex);
		if (not g.cached) {
			g.cached = true;
			g.processing.clear();
			for (auto& [priority, callback] : g.callbacks) {
				g.processing.emplace_back(callback.function);
			}
		}
	}

	for (void* callback : g.processing) {
		ZoneScopedN("Callback dispatch");
		if ((*static_cast<callback_t*>(callback))(static_cast<T&>(*this))) {
			return;
		}
	}
}

template<typename T>
  requires std::is_base_of_v<_detail::IEvent, T>
auto hasSubscribers() noexcept -> bool {
	auto& g = _detail::eventInfo(_detail::typeName<T>());
	std::scoped_lock _(g.mutex);
	return not g.callbacks.empty();
}

template<typename T, typename... Args>
  requires std::is_base_of_v<_detail::IEvent, T>
void send(Args&&... args) noexcept {
	ZoneScoped;
	static_assert(std::is_constructible_v<T, Args...>, "Invalid constructor for event type T");

	std::scoped_lock _(_detail::queueMutex());
	void* memory = _detail::allocate(sizeof(T), alignof(T));
	assert(memory);
	new (memory) T(std::forward<Args>(args)...);
}

}

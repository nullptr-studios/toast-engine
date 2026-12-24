/**
 * @file listener.inl
 * @brief Template bodies for Listener::subscribe() and Listener::unsubscribe()
 *
 * Each subscription wraps your callable in a lambda that checks the
 * listener's enabled flag and normalizes the four EventCallback shapes to
 * `bool(TEvent&)`. Included from listener.hpp.
 *
 * @ingroup api_events
 */

#pragma once

#include <functional>
#include <toast/events/listener.hpp>
#include <utility>

namespace event {

template<typename TEvent>
void Listener::unsubscribe(std::string_view name) noexcept {
	unsubscribeImpl(&Event<TEvent>::info(), name);
}

template<typename TEvent, EventCallback<TEvent&> F>
void Listener::subscribe(std::string name, F&& callback, i8 priority) noexcept {
	auto wrapper = [fn = std::forward<F>(callback), enabled = m.enabled](TEvent& e) mutable -> bool {
		if (not enabled->load()) {
			return false;
		}
		if constexpr (std::is_invocable_r_v<bool, F, TEvent&>) {
			return std::invoke(fn, e);
		} else if constexpr (std::is_invocable_v<F, TEvent&>) {
			std::invoke(fn, e);
			return false;
		} else if constexpr (std::is_invocable_r_v<bool, F>) {
			return std::invoke(fn);
		} else {
			std::invoke(fn);
			return false;
		}
	};

	auto it = Event<TEvent>::subscribe(priority, std::move(wrapper));
	m.callbacks.push_back({&Event<TEvent>::info(), std::move(name), it});
}

template<typename TEvent, EventCallback<TEvent&> F>
void Listener::subscribe(F&& callback, i8 priority) noexcept {
	subscribe<TEvent>("unnamed", std::forward<F>(callback), priority);
}

}

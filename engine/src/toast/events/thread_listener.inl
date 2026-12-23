/**
 * @file thread_listener.inl
 * @brief Template bodies for ThreadListener: subscribe, unsubscribe and the per-type receiver
 * @ingroup api_events
 */

#pragma once

#include <algorithm>
#include <toast/events/thread_listener.hpp>
#include <utility>

namespace event {

template<typename TEvent>
void ThreadListener::unsubscribe(std::string_view name) noexcept {
	const auto* info = &Event<TEvent>::info();
	std::erase_if(m.callbacks, [&](auto& pair) { return pair.second.info == info && pair.second.name == name; });
}

template<typename TEvent, EventCallback<TEvent&> F>
void ThreadListener::subscribe(std::string name, F&& callback, i8 priority) noexcept {
	callback_t cb = [fn = std::forward<F>(callback), enabled = m.enabled](_detail::IEvent& e) mutable -> bool {
		if (not enabled->load()) {
			return false;
		}
		if constexpr (std::is_invocable_r_v<bool, F, TEvent&>) {
			return std::invoke(fn, static_cast<TEvent&>(e));
		} else if constexpr (std::is_invocable_v<F, TEvent&>) {
			std::invoke(fn, static_cast<TEvent&>(e));
			return false;
		} else if constexpr (std::is_invocable_r_v<bool, F>) {
			return std::invoke(fn);
		} else {
			std::invoke(fn);
			return false;
		}
	};

	m.callbacks.emplace(priority, Handle {&Event<TEvent>::info(), std::move(name), std::move(cb)});
	listen<TEvent>();
}

template<typename TEvent, EventCallback<TEvent&> F>
void ThreadListener::subscribe(F&& callback, i8 priority) noexcept {
	subscribe<TEvent>("unnamed", std::forward<F>(callback), priority);
}

template<typename TEvent>
void ThreadListener::listen() noexcept {
	auto* info = &Event<TEvent>::info();
	if (std::ranges::any_of(m.receivers, [&](const Receiver& r) { return r.info == info; })) {
		return;
	}

	auto receiver = [this, info, enabled = m.enabled](TEvent& e) -> bool {
		if (enabled->load()) {
			push(info, std::make_unique<TEvent>(e));
		}
		return false;
	};

	m.receivers.push_back({info, Event<TEvent>::subscribe(0, std::move(receiver))});
}

}

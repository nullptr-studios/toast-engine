/**
 * @file thread_listener.cpp
 * @ingroup api_events
 */

#include "thread_listener.hpp"

#include <ranges>
#include <tracy/Tracy.hpp>

namespace event {

ThreadListener::ThreadListener() : ThreadListener(true) { }

ThreadListener::ThreadListener(bool state) {
	m.enabled = new std::atomic<bool>(state);
}

ThreadListener::~ThreadListener() {
	m.enabled->store(false);
	for (auto& r : m.receivers) {
		_detail::unsubscribe(*r.info, r.iterator);
	}
	{
		std::scoped_lock lock(m.queue_mutex);
		m.event_queue.clear();
	}
	_detail::deferDelete(m.enabled, [](void* p) { delete static_cast<std::atomic<bool>*>(p); });
}

void ThreadListener::clear() {
	const bool state = m.enabled->exchange(false);
	for (auto& r : m.receivers) {
		_detail::unsubscribe(*r.info, r.iterator);
	}
	m.receivers.clear();
	m.callbacks.clear();
	{
		std::scoped_lock lock(m.queue_mutex);
		m.event_queue.clear();
	}
	m.enabled->store(state);
}

void ThreadListener::push(const _detail::EventInfo* info, std::unique_ptr<_detail::IEvent> event) {
	std::scoped_lock lock(m.queue_mutex);
	m.event_queue.push_back({info, std::move(event)});
}

void ThreadListener::pollEvents() {
	ZoneScoped;
	std::vector<Queued> queue;
	{
		std::scoped_lock lock(m.queue_mutex);
		queue.swap(m.event_queue);
	}

	for (auto& [info, event] : queue) {
		for (auto& handle : std::views::values(m.callbacks)) {
			if (handle.info == info && handle.callback(*event)) {
				break;
			}
		}
	}
}

void ThreadListener::enabled(bool state) {    // NOLINT(readability-make-member-function-const)
	m.enabled->store(state);
}

auto ThreadListener::enabled() const -> bool {
	return m.enabled->load();
}

}

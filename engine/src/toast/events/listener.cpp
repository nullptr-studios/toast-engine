/**
 * @file listener.cpp
 * @ingroup api_events
 */

#include "listener.hpp"

namespace event {

Listener::Listener() : Listener(true) { }

Listener::Listener(bool state) {
	m.enabled = new std::atomic<bool>(state);
}

Listener::~Listener() {
	m.enabled->store(false);
	for (auto& handle : m.callbacks) {
		_detail::unsubscribe(*handle.info, handle.iterator);
	}
	_detail::deferDelete(m.enabled, [](void* p) { delete static_cast<std::atomic<bool>*>(p); });
}

void Listener::unsubscribeImpl(const _detail::EventInfo* info, std::string_view name) noexcept {
	std::erase_if(m.callbacks, [&](Handle& handle) {
		if (handle.info == info && handle.name == name) {
			_detail::unsubscribe(*handle.info, handle.iterator);
			return true;
		}
		return false;
	});
}

void Listener::enabled(bool state) {    // NOLINT(readability-make-member-function-const)
	m.enabled->store(state);
}

auto Listener::enabled() const -> bool {
	return m.enabled->load();
}

}

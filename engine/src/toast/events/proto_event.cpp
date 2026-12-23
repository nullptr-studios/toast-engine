/**
 * @file proto_event.cpp
 *
 * Listeners created through the C API are plain event::Listener objects kept
 * in a map by handle, so their callbacks run on the main thread during
 * event::pollEvents() like any other. The C# editor passes a function pointer
 * marked `UnmanagedCallersOnly` and a subscription id as `user_data`.
 *
 * Subscriptions are labeled with the message name, so
 * `events_listener_unsubscribe(handle, name)` removes every subscription to
 * that message on the handle, not just one. The C# Listener keeps one per
 * type, so it never notices.
 *
 * C API subscriptions survive a hot reload of the module that owns the event.
 * The unload step unsubscribes them (the glue between the listener and the
 * callback is that module's code) but keeps a record of each, and when the
 * reloaded module registers the event again they are subscribed again with
 * the new code. A send in between fails as "unknown event", as it would for
 * any unregistered name.
 *
 * @ingroup api_events
 */

#include "proto_event.hpp"

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <toast/ffi/events.h>
#include <toast/module_registry.hpp>
#include <vector>

namespace event {

namespace _detail {

/// A registered event and the module whose code its function pointers live in
struct Entry {
	_detail::ProtoEntry functions;    ///< Send, subscribe and unsubscribe for the type
	toast::ModuleId module;           ///< Owner; the entry is erased when this module unloads
};

/// A subscription made through events_listener_subscribe(), kept so it can be made again after a reload
struct CSubscription {
	u32 listener;               ///< Listener handle
	std::string name;           ///< Full protobuf name; also the label it was subscribed under
	event_callback callback;    ///< The caller's function (in the caller's code, so it survives our reloads)
	void* user_data;            ///< Passed back to `callback`
	i8 priority;                ///< Higher runs first
};

/// Everything the C API needs, behind one mutex
struct FFIState {
	std::mutex mutex;                                      ///< Guards every other member except `next_listener`
	std::map<std::string, Entry, std::less<>> registry;    ///< Exposed events by full protobuf message name
	std::vector<std::string> names;                        ///< Sorted copy of the registry keys, for events_name()
	std::map<u32, std::unique_ptr<Listener>> listeners;    ///< Listeners created by events_listener_create()
	std::vector<CSubscription> subscriptions;              ///< Every live C API subscription, in subscription order
	std::atomic<u32> next_listener = 1;                    ///< Next handle to hand out; 0 is never used
	bool hooked = false;                                   ///< The module-unload hook is installed
};

/// @return The C API state, leaked on purpose so it outlives module unloads at exit
static auto state() -> FFIState& {
	static FFIState& s = *new FFIState;
	return s;
}

/**
 * @brief Refreshes `s.names` from the registry, caller holds `s.mutex`
 * @param s State to update
 */
static void rebuildNames(FFIState& s) {
	s.names.clear();
	for (const auto& [name, _] : s.registry) {
		s.names.push_back(name);
	}
}

}

using namespace _detail;

namespace _detail {

void registerProtoEntry(std::string name, ProtoEntry entry, toast::ModuleId module) {
	auto& s = state();
	std::scoped_lock lock(s.mutex);

	if (!s.hooked) {
		s.hooked = true;
		toast::modules::onUnload("proto events", 100, [](toast::ModuleId id) {
			auto& st = state();
			std::scoped_lock l(st.mutex);
			// C API listeners subscribed to this module's events hold glue built by its code;
			// unsubscribe them now, while the library is still loaded, or the next send after a
			// reload runs a function that no longer exists. `subscriptions` keeps the records, and
			// registerProtoEntry() subscribes them again when the event is registered again.
			for (auto it = st.registry.begin(); it != st.registry.end();) {
				if (it->second.module != id) {
					++it;
					continue;
				}
				for (auto& [handle, listener] : st.listeners) {
					it->second.functions.unsubscribe(*listener, it->first.c_str());
				}
				it = st.registry.erase(it);
			}
			rebuildNames(st);
		});
	}

	const auto [it, inserted] = s.registry.insert_or_assign(std::move(name), Entry {entry, module});
	rebuildNames(s);

	// the event came back after its module was reloaded: the unload step dropped the C API
	// subscriptions to it (their glue was the old library's code), so make them again with the new
	// functions. Callers like the editor never notice the reload.
	if (inserted) {
		for (const auto& sub : s.subscriptions) {
			auto lit = s.listeners.find(sub.listener);
			if (sub.name == it->first && lit != s.listeners.end()) {
				entry.subscribe(*lit->second, sub.callback, sub.user_data, sub.priority, sub.name.c_str());
			}
		}
	}
}

}

}

extern "C" {

/// @return Handle of a new, enabled event::Listener owned by the C API, never 0
auto events_listener_create(void) noexcept -> uint32_t {
	auto& s = event::state();
	const u32 handle = s.next_listener.fetch_add(1);
	std::scoped_lock lock(s.mutex);
	s.listeners.emplace(handle, std::make_unique<event::Listener>());
	return handle;
}

/**
 * @brief Destroys a listener and all its subscriptions, unknown handles are ignored
 */
void events_listener_destroy(uint32_t handle) noexcept {
	auto& s = event::state();
	std::scoped_lock lock(s.mutex);
	s.listeners.erase(handle);
	std::erase_if(s.subscriptions, [&](const event::CSubscription& sub) { return sub.listener == handle; });
}

/**
 * @brief Subscribes a C callback to an exposed event
 */
auto events_listener_subscribe(
    uint32_t handle, const char* name, event_callback callback, void* user_data, signed char priority
) noexcept -> int {
	if (!name || !callback) {
		return -1;
	}
	auto& s = event::state();
	std::scoped_lock lock(s.mutex);
	auto lit = s.listeners.find(handle);
	auto eit = s.registry.find(name);
	if (lit == s.listeners.end() || eit == s.registry.end()) {
		return -1;
	}
	// under the lock so the listener can't be destroyed mid-call
	eit->second.functions.subscribe(*lit->second, callback, user_data, static_cast<i8>(priority), name);
	s.subscriptions.push_back({handle, name, callback, user_data, static_cast<i8>(priority)});
	return 0;
}

/**
 * @brief Removes every subscription to `name` on the listener
 */
void events_listener_unsubscribe(uint32_t handle, const char* name) noexcept {
	if (!name) {
		return;
	}
	auto& s = event::state();
	std::scoped_lock lock(s.mutex);
	// forget the record first, so an unsubscribe that lands while the event's module is reloading
	// isn't undone when the event is registered again
	std::erase_if(s.subscriptions, [&](const event::CSubscription& sub) { return sub.listener == handle && sub.name == name; });
	auto lit = s.listeners.find(handle);
	auto eit = s.registry.find(name);
	if (lit == s.listeners.end() || eit == s.registry.end()) {
		return;
	}
	eit->second.functions.unsubscribe(*lit->second, name);
}

/**
 * @brief Parses a serialized message and queues it as its C++ event
 * @threadsafe
 */
auto events_send(const char* name, const uint8_t* data, uint32_t size) noexcept -> int {
	if (!name) {
		return -1;
	}
	auto& s = event::state();
	event::_detail::ProtoEntry entry {};
	{
		std::scoped_lock lock(s.mutex);
		auto it = s.registry.find(name);
		if (it == s.registry.end()) {
			return -1;
		}
		entry = it->second.functions;
	}
	return entry.send(data, size);    // enqueue outside the lock
}

/// @return Number of exposed events currently registered
auto events_count(void) noexcept -> uint32_t {
	auto& s = event::state();
	std::scoped_lock lock(s.mutex);
	return static_cast<u32>(s.names.size());
}

/**
 * @brief Returns the message name at `index`, in sorted order
 */
auto events_name(uint32_t index) noexcept -> const char* {
	auto& s = event::state();
	std::scoped_lock lock(s.mutex);
	if (index >= s.names.size()) {
		return nullptr;
	}
	return s.names[index].c_str();
}
}

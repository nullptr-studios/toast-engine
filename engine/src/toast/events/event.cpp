#include "event.hpp"

#include "event_params.hpp"
#include "proto_event.hpp"

#include <cassert>
#include <chrono>
#include <memory_resource>
#include <toast/log.hpp>
#include <typeinfo>

namespace event {

std::unordered_map<std::type_index, EventSystem::EventInfo> EventSystem::event_data;
TOAST_SHARED_LOCKABLE(std::shared_mutex, EventSystem::registration_mutex, "Event registration");
TOAST_LOCKABLE(std::mutex, EventSystem::pool_mutex, "Event pool");
std::unordered_map<std::type_index, void (*)(const std::any&)> EventSystem::unsubscribe_map;
std::vector<std::unique_ptr<void, void (*)(void*)>> EventSystem::deletion_queue;
TOAST_LOCKABLE(std::mutex, EventSystem::deletion_mutex, "Event deletion");

namespace {
struct Pool {
	alignas(64) std::array<std::byte, 1024> buffer;
	std::pmr::monotonic_buffer_resource pool;
	std::vector<_detail::IEvent*> queue;

	Pool() : pool(buffer.data(), buffer.size()) { }
};

std::array<Pool, 2> pools;
uint8_t index = 0;
}

namespace _detail {

auto allocate(std::size_t size, std::size_t align) noexcept -> void* {
	void* mem = pools[index].pool.allocate(size, align);
	pools[index].queue.push_back(reinterpret_cast<IEvent*>(mem));
	return mem;
}

}

void EventSystem::unsubscribeAny(std::type_index type, const std::any& iterator) {
	void (*unsubscribe)(const std::any&) = nullptr;
	{
		std::shared_lock lock(registration_mutex);
		const auto found = unsubscribe_map.find(type);
		if (found == unsubscribe_map.end()) {
			return;
		}
		unsubscribe = found->second;
	}
	unsubscribe(iterator);
}

void pollEvents() noexcept {
	ZoneScoped;

	// delete callbacks
	{
		std::scoped_lock _(EventSystem::deletion_mutex);
		EventSystem::deletion_queue.clear();
	}

	// swap memory pool
	uint32_t idx;
	{
		std::scoped_lock _(EventSystem::pool_mutex);
		idx = index;
		index = (index + 1) % pools.size();
	}

	// notify events
	const EventParams& params = eventParams();
	const bool log_all = params.log_dispatch;
	const float slow_limit_ms = params.slow_warning;
	for (auto& event : pools[idx].queue) {
		if (!log_all && slow_limit_ms <= 0.0F) {
			event->notify();
		} else {
			const auto started = std::chrono::steady_clock::now();
			event->notify();
			const float took_ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - started).count();
			if (log_all) {
				TOAST_INFO("Events", "{} took {:.3f} ms", typeid(*event).name(), took_ms);
			} else if (took_ms > slow_limit_ms) {
				TOAST_WARN("Events", "{} took {:.2f} ms to dispatch", typeid(*event).name(), took_ms);
			}
		}
		std::destroy_at(event);
	}

	// reset memory pool
	pools[idx].queue.clear();
	pools[idx].pool.release();
}

namespace {
std::mutex ffi_mutex;
std::map<std::string, _detail::ProtoEntry, std::less<>> ffi_registry;
std::vector<const std::string*> names;
std::map<uint32_t, std::unique_ptr<Listener>> listeners;
std::atomic<uint32_t> next_listener = 1;
}

namespace _detail {

void registerProtoEntry(std::string name, ProtoEntry entry) {
	std::scoped_lock lock {ffi_mutex};
	auto [it, inserted] = ffi_registry.emplace(std::move(name), entry);
	if (inserted) {
		names.push_back(&it->first);
	}
}

}

void registerProtoEvents() {
	static bool done = false;
	if (done) {
		return;
	}
	done = true;

	// Every TOAST_PROTO_EVENT(...) pushed a registrar at static-init
	for (auto registrar : _detail::protoRegistrars()) {
		registrar();
	}
}

}

extern "C" {

auto events_listener_create(void) noexcept -> uint32_t {
	auto listener = std::make_unique<event::Listener>();
	uint32_t handle = event::next_listener.fetch_add(1);
	std::scoped_lock lock(event::ffi_mutex);
	event::listeners.emplace(handle, std::move(listener));
	return handle;
}

void events_listener_destroy(uint32_t handle) noexcept {
	std::scoped_lock lock(event::ffi_mutex);
	event::listeners.erase(handle);
}

auto events_listener_subscribe(
    uint32_t handle, const char* name, event_callback callback, void* user_data, char priority
) noexcept -> int {
	if (!name || !callback) {
		return -1;
	}
	std::scoped_lock lock(event::ffi_mutex);
	auto lit = event::listeners.find(handle);
	if (lit == event::listeners.end()) {
		return -1;
	}
	auto eit = event::ffi_registry.find(name);
	if (eit == event::ffi_registry.end()) {
		return -1;
	}
	// Subscribe under the lock so the listener can't be destroyed mid-call
	eit->second.subscribe(*lit->second, callback, user_data, priority, name);
	return 0;
}

void events_listener_unsubscribe(uint32_t handle, const char* name) noexcept {
	if (!name) {
		return;
	}
	std::scoped_lock lock(event::ffi_mutex);
	auto lit = event::listeners.find(handle);
	if (lit == event::listeners.end()) {
		return;
	}
	auto eit = event::ffi_registry.find(name);
	if (eit == event::ffi_registry.end()) {
		return;
	}
	eit->second.unsubscribe(*lit->second, name);
}

auto events_send(const char* name, const uint8_t* data, uint32_t size) noexcept -> int {
	if (!name) {
		return -1;
	}
	event::_detail::ProtoEntry entry;
	{
		std::scoped_lock lock(event::ffi_mutex);
		auto it = event::ffi_registry.find(name);
		if (it == event::ffi_registry.end()) {
			return -1;
		}
		entry = it->second;
	}
	return entry.send(data, size);    // enqueue outside the lock
}

auto events_count(void) noexcept -> uint32_t {
	std::scoped_lock lock(event::ffi_mutex);
	return static_cast<uint32_t>(event::names.size());
}

auto events_name(uint32_t index) noexcept -> const char* {
	std::scoped_lock lock(event::ffi_mutex);
	if (index >= event::names.size()) {
		return nullptr;
	}
	return event::names[index]->c_str();
}
}

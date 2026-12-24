/**
 * @file event.cpp
 *
 * Queued events live in one of two pools. Each pool is a 4 KiB inline buffer
 * behind a `std::pmr::monotonic_buffer_resource` (it falls back to the heap
 * when a frame sends more than that) plus a vector of the events in send
 * order. send() writes into the active pool; pollEvents() flips the active
 * index and walks the other one.
 *
 * @ingroup api_events
 */

#include "event.hpp"

#include "event_internal.hpp"
#include "event_params.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <memory_resource>
#include <toast/log.hpp>
#include <unordered_map>

namespace event::_detail {

/// Transparent string hash so the registry can be searched with a `string_view` without allocating
struct NameHash {
	/// Opts in to heterogeneous lookup
	using is_transparent = void;

	/**
	 * @brief Hashes the name
	 * @param s Event name
	 * @return Its hash, the same for a string and a view of it
	 */
	auto operator()(std::string_view s) const noexcept -> usize { return std::hash<std::string_view> {}(s); }
};

/// Every event type seen so far, keyed by typeName<T>()
struct Registry {
	std::mutex mutex;    ///< Guards `types` (not the EventInfo contents)
	std::unordered_map<std::string, EventInfo, NameHash, std::equal_to<>>
	    types;           ///< Node-based, so EventInfo references never move
};

/**
 * @brief The process-wide registry, never destroyed
 * @return The registry
 */
static auto registry() -> Registry& {
	// leaked on purpose: other statics still use it while modules unload at exit
	static Registry& r = *new Registry;
	return r;
}

/// One of the two queue buffers
struct Pool {
	alignas(64) std::array<std::byte, 4096> buffer;    ///< Inline storage used before the resource falls back to the heap
	std::pmr::monotonic_buffer_resource pool;          ///< Bump allocator over `buffer`; released after each dispatch
	std::vector<IEvent*> queue;                        ///< Events in the order they were sent

	                                                   /// Points the allocator at the inline buffer
	Pool() : pool(buffer.data(), buffer.size()) { }
};

/// The two queue buffers: send() fills `pools[pool_index]`, pollEvents() drains the other
static std::array<Pool, 2> pools;
/// Buffer that send() currently writes into
static u8 pool_index = 0;
/// Guards `pools` and `pool_index`
static std::mutex queue_mutex;

/// A delete postponed by deferDelete()
struct Deferred {
	void* p;                   ///< Object to destroy
	void (*destroy)(void*);    ///< How to destroy it
};

/// Guards `deletion_queue`
static std::mutex deletion_mutex;
/// Deletes waiting for the next flushDeferred()
static std::vector<Deferred> deletion_queue;

/// Number of pollEvents() calls running right now, on any thread
static std::atomic<u32> dispatching = 0;
/// Number of live UnloadScope objects
static std::atomic<u32> unloading = 0;

UnloadScope::UnloadScope() noexcept {
	unloading.fetch_add(1);
}

UnloadScope::~UnloadScope() noexcept {
	unloading.fetch_sub(1);
}

auto eventInfo(std::string_view type_name) noexcept -> EventInfo& {
	auto& r = registry();
	std::scoped_lock lock(r.mutex);
	auto it = r.types.find(type_name);
	if (it == r.types.end()) {
		it = r.types.try_emplace(std::string(type_name)).first;
		it->second.name = type_name;
		TOAST_TRACE("Events", "Registering event type {}", type_name);
	}
	return it->second;
}

void unsubscribe(EventInfo& info, CallbackMap::iterator it) noexcept {
	Callback cb;
	{
		std::scoped_lock _(info.mutex);
		cb = it->second;
		info.cached = false;
		info.callbacks.erase(it);
	}
	deferDelete(cb.function, cb.destroy);
}

void deferDelete(void* p, void (*destroy)(void*)) noexcept {
	if (unloading.load() > 0 || dispatching.load() == 0) {
		destroy(p);
		return;
	}
	std::scoped_lock _(deletion_mutex);
	deletion_queue.push_back({p, destroy});
}

auto allocate(usize size, usize align) noexcept -> void* {
	void* mem = pools[pool_index].pool.allocate(size, align);
	pools[pool_index].queue.push_back(static_cast<IEvent*>(mem));
	return mem;
}

auto queueMutex() noexcept -> std::mutex& {
	return queue_mutex;
}

void flushDeferred() noexcept {
	std::vector<Deferred> deletions;
	{
		std::scoped_lock _(deletion_mutex);
		deletions.swap(deletion_queue);
	}
	for (auto& d : deletions) {
		d.destroy(d.p);
	}
}

void dispatchPending() noexcept {
	for (i32 i = 0; i < 4; ++i) {
		bool empty;
		{
			std::scoped_lock _(queue_mutex);
			empty = pools[0].queue.empty() && pools[1].queue.empty();
		}
		if (empty) {
			break;
		}
		pollEvents();
	}
	flushDeferred();
}

}

namespace event {

void pollEvents() noexcept {
	ZoneScoped;
	using namespace _detail;

	// nested poll must not swap pools back
	thread_local u32 depth = 0;
	const bool nested = depth > 0;

	/// Tracks nesting on this thread and the global dispatch count for deferDelete()
	struct Depth {
		Depth() {
			++depth;
			dispatching.fetch_add(1);
		}

		~Depth() {
			--depth;
			dispatching.fetch_sub(1);
		}
	} guard;

	// deletes postponed during the previous dispatch are safe now: no callback is running yet
	if (!nested) {
		flushDeferred();
	}

	// pick the buffer to drain and point send() at the other one. A nested call drains the buffer that
	// is currently receiving, i.e. whatever the outer dispatch's callbacks have sent so far
	u8 idx;
	{
		std::scoped_lock _(queue_mutex);
		idx = pool_index;
		if (!nested) {
			pool_index = static_cast<u8>((pool_index + 1) % pools.size());
		}
	}

	const EventParams& params = eventParams();
	const bool log_all = params.log_dispatch;
	const f32 slow_limit_ms = params.slow_warning;
	// index loop with the size re-read under the lock each time: a nested call (or another thread, for
	// a buffer that's still receiving) may append while we walk, and the vector can reallocate
	for (usize i = 0;; ++i) {
		IEvent* ev;
		{
			std::scoped_lock _(queue_mutex);
			if (i >= pools[idx].queue.size()) {
				break;
			}
			ev = pools[idx].queue[i];
		}
		if (!log_all && slow_limit_ms <= 0.0F) {
			ev->notify();
		} else {
			const auto started = std::chrono::steady_clock::now();
			ev->notify();
			const f32 took_ms = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - started).count();
			if (log_all) {
				TOAST_INFO("Events", "{} took {:.3f} ms", ev->eventName(), took_ms);
			} else if (took_ms > slow_limit_ms) {
				TOAST_WARN("Events", "{} took {:.2f} ms to dispatch", ev->eventName(), took_ms);
			}
		}
		std::destroy_at(ev);
	}

	// every event in the buffer is destroyed; give the memory back. Only the outer call and the first
	// nested level reset their buffer, deeper levels leave it to them
	if (depth <= 2) {
		std::scoped_lock _(queue_mutex);
		pools[idx].queue.clear();
		pools[idx].pool.release();
	}
}

}

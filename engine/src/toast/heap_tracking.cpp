/**
 * @file heap_tracking.cpp
 *
 * Only compiled into builds with both `TRACY_ENABLE` and `TOAST_TRACK_HEAP`;
 * otherwise this file is empty. Set `TOAST_HEAP_CALLSTACK_DEPTH` above 0 to
 * record a callstack per allocation (slow, and it turns off dbghelp
 * symbolization in log backtraces, see backtrace.cpp).
 *
 * The tricky part is that allocations cross DLL boundaries: an extension may
 * free memory the engine allocated and the other way round, and not every
 * module reports to Tracy. Tracy rejects a free it never saw an alloc for,
 * and an alloc at an address it thinks is still live. So we keep our own set
 * of live pointers (sharded 64 ways to cut lock contention) and only report
 * frees for pointers in it. The set is reset each time a Tracy session ends,
 * so a new connection starts clean.
 *
 * @ingroup api_diagnostics
 */

// forward to malloc and free so memory crosses dll boundaries
#if defined(TRACY_ENABLE) && defined(TOAST_TRACK_HEAP)

#include <atomic>
#include <cstdint>
#include <cstdlib>
#ifdef _WIN32
#include <malloc.h>
#endif
#include <cstring>
#include <mutex>
#include <new>
#include <tracy/Tracy.hpp>

#ifndef TOAST_HEAP_CALLSTACK_DEPTH
#define TOAST_HEAP_CALLSTACK_DEPTH 0
#endif

namespace _detail {

/**
 * @brief Open-addressing hash set of live pointers, allocated with calloc so it never recurses into operator new
 *
 * Linear probing, kept at most half full, with backward-shift deletion so
 * there are no tombstones. Each operation first syncs to the current Tracy
 * session epoch and wipes itself if a session ended since it was last used.
 */
class LiveSet {
public:
	/**
	 * @brief Adds @p key
	 * @param key    Pointer value; never 0
	 * @param epoch  Current session epoch
	 * @return False if it was already there (freed by a module that doesn't report, then reused) or if growing failed, so
	 *         tracking degrades instead of crashing
	 */
	auto insert(std::uintptr_t key, u32 epoch) -> bool {
		std::scoped_lock lock(m_mutex);
		sync(epoch);
		if (m_count * 2 >= m_capacity && not grow()) {
			return true;
		}
		const usize mask = m_capacity - 1;
		for (usize i = hash(key) & mask;; i = (i + 1) & mask) {
			if (m_slots[i] == key) {
				return false;
			}
			if (m_slots[i] == 0) {
				m_slots[i] = key;
				++m_count;
				return true;
			}
		}
	}

	/**
	 * @brief Removes @p key
	 * @param key    Pointer value
	 * @param epoch  Current session epoch
	 * @return True if it was present, meaning Tracy saw the allocation and should see the free
	 */
	auto erase(std::uintptr_t key, u32 epoch) -> bool {
		// Find the slot, then backward-shift
		// walk the run after it and pull back every entry whose home slot is at or before the hole
		// (taking wrap-around into account), so later lookups never hit a false gap
		std::scoped_lock lock(m_mutex);
		sync(epoch);
		if (m_count == 0) {
			return false;
		}
		const usize mask = m_capacity - 1;
		usize i = hash(key) & mask;
		while (m_slots[i] != key) {
			if (m_slots[i] == 0) {
				return false;
			}
			i = (i + 1) & mask;
		}
		// backward shift so lookups never need tombstones
		for (usize j = i;;) {
			j = (j + 1) & mask;
			if (m_slots[j] == 0) {
				break;
			}
			const usize home = hash(m_slots[j]) & mask;
			if (const bool movable = i <= j ? (home <= i || home > j) : (home <= i && home > j)) {
				m_slots[i] = m_slots[j];
				i = j;
			}
		}
		m_slots[i] = 0;
		--m_count;
		return true;
	}

private:
	/**
	 * @brief Fibonacci hash of a pointer, ignoring the low 4 bits (allocations are 16-byte aligned)
	 * @param key  Pointer value
	 * @return Hash; mask it with the capacity
	 */
	static auto hash(std::uintptr_t key) -> usize { return static_cast<usize>((key >> 4) * 0x9E3779B97F4A7C15ull >> 20); }

	/**
	 * @brief Clears the set if @p epoch moved on since the last call
	 * @param epoch  Current session epoch
	 */
	void sync(u32 epoch) {
		if (epoch != m_epoch) {
			m_epoch = epoch;
			m_count = 0;
			if (m_slots != nullptr) {
				std::memset(m_slots, 0, m_capacity * sizeof(std::uintptr_t));
			}
		}
	}

	/**
	 * @brief Doubles the table (first size 1024) and rehashes
	 * @return False if calloc failed
	 */
	auto grow() -> bool {
		const usize capacity = m_capacity == 0 ? 1024 : m_capacity * 2;
		auto* slots = static_cast<std::uintptr_t*>(std::calloc(capacity, sizeof(std::uintptr_t)));    // NOLINT(*-no-malloc)
		if (slots == nullptr) {
			return false;
		}
		const usize mask = capacity - 1;
		for (usize i = 0; i < m_capacity; ++i) {
			if (m_slots[i] == 0) {
				continue;
			}
			usize j = hash(m_slots[i]) & mask;
			while (slots[j] != 0) {
				j = (j + 1) & mask;
			}
			slots[j] = m_slots[i];
		}
		std::free(m_slots);    // NOLINT(*-no-malloc)
		m_slots = slots;
		m_capacity = capacity;
		return true;
	}

	std::mutex m_mutex;                   ///< Guards the table
	std::uintptr_t* m_slots = nullptr;    ///< Slots; 0 means empty
	usize m_capacity = 0;                 ///< Slot count, a power of two
	usize m_count = 0;                    ///< Live entries
	u32 m_epoch = 0;                      ///< Session epoch the contents belong to
};

/// Number of independent sets; a pointer's shard comes from the top bits of its hash
constexpr usize k_shard_count = 64;

/// One set per cache line so shards don't false-share
struct alignas(64) Shard {
	LiveSet set;    ///< The shard's set
};

/**
 * @brief Returns the shard table, a function-local static so it exists before any global constructor allocates
 * @return Pointer to k_shard_count shards
 */
static auto shards() -> Shard* {
	static Shard table[k_shard_count];    // NOLINT(*-avoid-c-arrays)
	return table;
}

/**
 * @brief Picks the shard for @p ptr
 * @param ptr  The pointer
 * @return Its shard's set
 */
static auto shardFor(void* ptr) -> LiveSet& {
	return shards()[((reinterpret_cast<std::uintptr_t>(ptr) >> 4) * 0x9E3779B97F4A7C15ull >> 58) % k_shard_count].set;
}

static std::atomic<u32> g_epoch {1};                 ///< Tracy session counter; bumped when a profiler disconnects
static std::atomic<bool> g_was_connected {false};    ///< Whether a profiler was connected at the last check

/**
 * @brief Returns whether Tracy is connected, bumping the epoch on disconnect
 *
 * Nothing is tracked without a connection, which keeps the overhead near zero
 * when no profiler is attached
 *
 * @return True while connected
 */
static auto sessionActive() -> bool {
	if (TracyIsConnected) {
		if (not g_was_connected.load(std::memory_order_relaxed)) {
			g_was_connected.store(true, std::memory_order_relaxed);
		}
		return true;
	}
	if (g_was_connected.exchange(false, std::memory_order_relaxed)) {
		g_epoch.fetch_add(1, std::memory_order_relaxed);
	}
	return false;
}

/**
 * @brief Tells Tracy @p ptr was freed, with a callstack if configured
 * @param ptr  The pointer
 */
static void reportFree(void* ptr) {
#if TOAST_HEAP_CALLSTACK_DEPTH > 0
	TracyFreeS(ptr, TOAST_HEAP_CALLSTACK_DEPTH);
#else
	TracyFree(ptr);
#endif
}

/**
 * @brief Records an allocation; if the address is already in the set, its old block was freed somewhere we didn't see,
 * so we report that free first
 * @param ptr   New block
 * @param size  Requested size
 */
static void trackAlloc(void* ptr, usize size) {
	if (ptr == nullptr || not sessionActive()) {
		return;
	}
	const auto epoch = g_epoch.load(std::memory_order_relaxed);
	if (not shardFor(ptr).insert(reinterpret_cast<std::uintptr_t>(ptr), epoch)) {
		// freed by a module that does not report to Tracy
		reportFree(ptr);
	}
#if TOAST_HEAP_CALLSTACK_DEPTH > 0
	TracyAllocS(ptr, size, TOAST_HEAP_CALLSTACK_DEPTH);
#else
	TracyAlloc(ptr, size);
#endif
}

/**
 * @brief Records a free, reporting it only if we reported the matching allocation
 * @param ptr  Freed block
 */
static void trackFree(void* ptr) {
	if (ptr == nullptr || not sessionActive()) {
		return;
	}
	const auto epoch = g_epoch.load(std::memory_order_relaxed);
	if (shardFor(ptr).erase(reinterpret_cast<std::uintptr_t>(ptr), epoch)) {
		reportFree(ptr);
	}
}

/**
 * @brief malloc that never returns null for a zero-byte request
 * @param size  Bytes
 * @return The block, or null when out of memory
 */
static auto allocate(usize size) -> void* {
	return std::malloc(size != 0 ? size : 1);    // NOLINT(*-no-malloc)
}

/**
 * @brief Aligned allocation: `_aligned_malloc` on Windows, `aligned_alloc` with the size rounded up elsewhere
 * @param size       Bytes
 * @param alignment  Power of two
 * @return The block, or null
 */
static auto allocateAligned(usize size, usize alignment) -> void* {
	if (size == 0) {
		size = 1;
	}
#ifdef _WIN32
	return _aligned_malloc(size, alignment);
#else
	// aligned_alloc wants a size that is a multiple of the alignment
	if (size > static_cast<usize>(-1) - alignment + 1) {
		return nullptr;
	}
	return std::aligned_alloc(alignment, (size + alignment - 1) / alignment * alignment);
#endif
}

/**
 * @brief Frees a block from allocateAligned(), Windows needs `_aligned_free` for those
 * @param ptr  The block
 */
static void releaseAligned(void* ptr) {
#ifdef _WIN32
	_aligned_free(ptr);
#else
	std::free(ptr);    // NOLINT(*-no-malloc)
#endif
}

/**
 * @brief The standard `operator new` loop: try, call the new-handler, retry, or throw `std::bad_alloc`
 * @param size  Bytes
 * @return The tracked block
 */
static auto allocateOrThrow(usize size) -> void* {
	while (true) {
		if (void* ptr = allocate(size)) {
			trackAlloc(ptr, size);
			return ptr;
		}
		std::new_handler handler = std::get_new_handler();
		if (handler == nullptr) {
			throw std::bad_alloc();
		}
		handler();
	}
}

/**
 * @brief allocateOrThrow() for over-aligned types
 * @param size       Bytes
 * @param alignment  Alignment
 * @return The tracked block
 */
static auto allocateOrThrowAligned(usize size, std::align_val_t alignment) -> void* {
	while (true) {
		if (void* ptr = allocateAligned(size, static_cast<usize>(alignment))) {
			trackAlloc(ptr, size);
			return ptr;
		}
		std::new_handler handler = std::get_new_handler();
		if (handler == nullptr) {
			throw std::bad_alloc();
		}
		handler();
	}
}

/**
 * @brief Nothrow variant: null instead of `std::bad_alloc`
 * @param size  Bytes
 * @return The block, or null
 */
static auto allocateNoThrow(usize size) noexcept -> void* {
	try {
		return allocateOrThrow(size);
	} catch (...) { return nullptr; }
}

/**
 * @brief Nothrow aligned variant
 * @param size       Bytes
 * @param alignment  Alignment
 * @return The block, or null
 */
static auto allocateNoThrowAligned(usize size, std::align_val_t alignment) noexcept -> void* {
	try {
		return allocateOrThrowAligned(size, alignment);
	} catch (...) { return nullptr; }
}

/**
 * @brief Untracks and frees a normal block
 * @param ptr  The block, or null
 */
static void release(void* ptr) noexcept {
	trackFree(ptr);
	std::free(ptr);    // NOLINT(*-no-malloc)
}

/**
 * @brief Untracks and frees an aligned block
 * @param ptr  The block, or null
 */
static void releaseTrackedAligned(void* ptr) noexcept {
	trackFree(ptr);
	releaseAligned(ptr);
}

}

using namespace ::_detail;

// Every replaceable global operator new and delete follows
// They all route to the helpers above

/// Replaces global `operator new`; tracked
auto operator new(usize size) -> void* {
	return allocateOrThrow(size);
}

/// Replaces global `operator new[]`; tracked
auto operator new[](usize size) -> void* {
	return allocateOrThrow(size);
}

/// Nothrow `operator new`; returns null instead of throwing
auto operator new(usize size, const std::nothrow_t&) noexcept -> void* {
	return allocateNoThrow(size);
}

/// Nothrow `operator new[]`
auto operator new[](usize size, const std::nothrow_t&) noexcept -> void* {
	return allocateNoThrow(size);
}

/// Over-aligned `operator new`
auto operator new(usize size, std::align_val_t alignment) -> void* {
	return allocateOrThrowAligned(size, alignment);
}

/// Over-aligned `operator new[]`
auto operator new[](usize size, std::align_val_t alignment) -> void* {
	return allocateOrThrowAligned(size, alignment);
}

/// Over-aligned nothrow `operator new`
auto operator new(usize size, std::align_val_t alignment, const std::nothrow_t&) noexcept -> void* {
	return allocateNoThrowAligned(size, alignment);
}

/// Over-aligned nothrow `operator new[]`
auto operator new[](usize size, std::align_val_t alignment, const std::nothrow_t&) noexcept -> void* {
	return allocateNoThrowAligned(size, alignment);
}

/// Replaces global `operator delete`; tracked
void operator delete(void* ptr) noexcept {
	release(ptr);
}

/// Replaces global `operator delete[]`
void operator delete[](void* ptr) noexcept {
	release(ptr);
}

/// Sized `operator delete`; the size is ignored
void operator delete(void* ptr, usize) noexcept {
	release(ptr);
}

/// Sized `operator delete[]`
void operator delete[](void* ptr, usize) noexcept {
	release(ptr);
}

/// Nothrow `operator delete`, called when a nothrow new's constructor throws
void operator delete(void* ptr, const std::nothrow_t&) noexcept {
	release(ptr);
}

/// Nothrow `operator delete[]`
void operator delete[](void* ptr, const std::nothrow_t&) noexcept {
	release(ptr);
}

/// Over-aligned `operator delete`
void operator delete(void* ptr, std::align_val_t) noexcept {
	releaseTrackedAligned(ptr);
}

/// Over-aligned `operator delete[]`
void operator delete[](void* ptr, std::align_val_t) noexcept {
	releaseTrackedAligned(ptr);
}

/// Sized over-aligned `operator delete`
void operator delete(void* ptr, usize, std::align_val_t) noexcept {
	releaseTrackedAligned(ptr);
}

/// Sized over-aligned `operator delete[]`
void operator delete[](void* ptr, usize, std::align_val_t) noexcept {
	releaseTrackedAligned(ptr);
}

/// Over-aligned nothrow `operator delete`
void operator delete(void* ptr, std::align_val_t, const std::nothrow_t&) noexcept {
	releaseTrackedAligned(ptr);
}

/// Over-aligned nothrow `operator delete[]`
void operator delete[](void* ptr, std::align_val_t, const std::nothrow_t&) noexcept {
	releaseTrackedAligned(ptr);
}

#endif

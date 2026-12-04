#include "brick_pool.hpp"

#include <cassert>
#include <new>

namespace voxel {

namespace {

[[nodiscard]]
constexpr auto packHead(uint32_t id, uint32_t tag) noexcept -> uint64_t {
	return (static_cast<uint64_t>(tag) << 32) | id;
}

[[nodiscard]]
constexpr auto headId(uint64_t head) noexcept -> uint32_t {
	return static_cast<uint32_t>(head);
}

[[nodiscard]]
constexpr auto headTag(uint64_t head) noexcept -> uint32_t {
	return static_cast<uint32_t>(head >> 32);
}

}

BrickPool::BrickPool(uint32_t capacity)
    : m_capacity(capacity),
      m_free_head(packHead(k_invalid_brick, 0)),
      m_next_free(std::make_unique_for_overwrite<uint32_t[]>(capacity)),     // NOLINT(modernize-avoid-c-arrays)
      m_references(std::make_unique_for_overwrite<uint32_t[]>(capacity)),    // NOLINT(modernize-avoid-c-arrays)
      m_occupancy(
          static_cast<BrickOccupancy*>(std::malloc(sizeof(BrickOccupancy) * capacity))
      ) {                                                                    // NOLINT(cppcoreguidelines-no-malloc)
	assert(capacity < k_invalid_brick);
	if (!m_occupancy) {
		throw std::bad_alloc();
	}
#ifndef NDEBUG
	// only the double free assert reads it so release builds skip the array and its store per allocation
	m_is_free = std::make_unique<std::atomic<bool>[]>(capacity);    // NOLINT(modernize-avoid-c-arrays)
#endif

	// Nothing here is written up front so untouched capacity costs no RAM; allocate clears or the caller overwrites
	m_material = std::make_unique_for_overwrite<uint8_t[]>(    // NOLINT(modernize-avoid-c-arrays)
	    static_cast<size_t>(capacity) * k_brick_material_bytes
	);    // NOLINT(modernize-avoid-c-arrays)
}

auto BrickPool::allocate(bool cleared) -> uint32_t {
	uint64_t head = m_free_head.load(std::memory_order_acquire);
	while (headId(head) != k_invalid_brick) {
		const uint32_t id = headId(head);
		const uint32_t next = std::atomic_ref(m_next_free[id]).load(std::memory_order_relaxed);
		if (m_free_head.compare_exchange_weak(head, packHead(next, headTag(head) + 1), std::memory_order_acquire)) {
#ifndef NDEBUG
			m_is_free[id].store(false, std::memory_order_relaxed);
#endif
			std::atomic_ref(m_references[id]).store(1, std::memory_order_release);
			m_allocated.fetch_add(1, std::memory_order_relaxed);
			if (cleared) {
				clearBrick(id);
			}
			return id;
		}
	}

	uint32_t unused = m_next_unused.load(std::memory_order_relaxed);
	do {
		if (unused >= m_capacity) {
			return k_invalid_brick;
		}
	} while (!m_next_unused.compare_exchange_weak(unused, unused + 1, std::memory_order_acq_rel));

	m_allocated.fetch_add(1, std::memory_order_relaxed);
	std::atomic_ref(m_references[unused]).store(1, std::memory_order_release);
	if (cleared) {
		clearBrick(unused);
	}
	return unused;
}

void BrickPool::free(uint32_t id) {
	assert(isValid(id));
	const uint32_t previous = std::atomic_ref(m_references[id]).fetch_sub(1, std::memory_order_acq_rel);
	assert(previous != 0 && "brick released without an owner");
	if (previous != 1) {
		return;
	}
	assert(!m_is_free[id].exchange(true, std::memory_order_relaxed) && "brick freed twice");

	uint64_t head = m_free_head.load(std::memory_order_relaxed);
	do {
		std::atomic_ref(m_next_free[id]).store(headId(head), std::memory_order_relaxed);
	} while (!m_free_head.compare_exchange_weak(head, packHead(id, headTag(head) + 1), std::memory_order_release));
	m_allocated.fetch_sub(1, std::memory_order_relaxed);
}

void BrickPool::retain(uint32_t id) {
	assert(isValid(id));
	const uint32_t previous = std::atomic_ref(m_references[id]).fetch_add(1, std::memory_order_acq_rel);
	assert(previous != 0 && "cannot retain a freed brick");
}

auto BrickPool::referenceCount(uint32_t id) const noexcept -> uint32_t {
	assert(isValid(id));
	return std::atomic_ref(m_references[id]).load(std::memory_order_acquire);
}

void BrickPool::clearBrick(uint32_t id) {
	assert(id < m_capacity);
	const size_t base = static_cast<size_t>(id) * k_brick_material_bytes;
	std::fill_n(m_material.get() + base, k_brick_material_bytes, k_empty_palette_index);
	m_occupancy[id] = BrickOccupancy {};
}

}

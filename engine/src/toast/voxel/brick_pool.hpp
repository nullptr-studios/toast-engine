/**
 * @file brick_pool.hpp
 * @author dario
 * @date 08/09/2026
 */

#pragma once
#include "brick.hpp"
#include "voxel_constants.hpp"

#include <atomic>
#include <bit>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>
#include <toast/export.hpp>
#include <vector>

namespace voxel {

inline constexpr size_t k_brick_material_bytes = static_cast<size_t>(k_brick_voxel_count);

inline constexpr uint32_t k_invalid_brick = k_brick_payload_mask;

/// @note Allocate and free are thread safe, rest is not
class TOAST_API BrickPool {
public:
	explicit BrickPool(uint32_t capacity);

	/// @param cleared false leaves stale contents for a caller that overwrites the whole brick
	/// @returns k_invalid_brick when the pool is exhausted
	[[nodiscard]]
	auto allocate(bool cleared = true) -> uint32_t;

	/// @brief The id must come from allocate and not already be freed
	void free(uint32_t id);
	/// Retain a brick for another volume or a query snapshot.
	void retain(uint32_t id);
	[[nodiscard]]
	auto referenceCount(uint32_t id) const noexcept -> uint32_t;

	[[nodiscard]]
	auto material(uint32_t id) -> std::span<uint8_t, k_brick_material_bytes> {
		assert(isValid(id));
		return std::span<uint8_t, k_brick_material_bytes>(
		    m_material.get() + (static_cast<size_t>(id) * k_brick_material_bytes), k_brick_material_bytes
		);
	}

	[[nodiscard]]
	auto material(uint32_t id) const -> std::span<const uint8_t, k_brick_material_bytes> {
		assert(isValid(id));
		return std::span<const uint8_t, k_brick_material_bytes>(
		    m_material.get() + (static_cast<size_t>(id) * k_brick_material_bytes), k_brick_material_bytes
		);
	}

	[[nodiscard]]
	auto occupancy(uint32_t id) -> BrickOccupancy& {
		assert(isValid(id));
		return m_occupancy[id];
	}

	[[nodiscard]]
	auto occupancy(uint32_t id) const -> const BrickOccupancy& {
		assert(isValid(id));
		return m_occupancy[id];
	}

	[[nodiscard]]
	auto capacity() const noexcept -> uint32_t {
		return m_capacity;
	}

	[[nodiscard]]
	auto allocatedCount() const noexcept -> uint32_t {
		return m_allocated.load(std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto freeCount() const noexcept -> uint32_t {
		return m_capacity - allocatedCount();
	}

	[[nodiscard]]
	auto slotsInUse() const noexcept -> uint32_t {
		return m_next_unused.load(std::memory_order_acquire);
	}

	[[nodiscard]]
	auto isValid(uint32_t id) const noexcept -> bool {
		return id < m_next_unused.load(std::memory_order_acquire);
	}

private:
	void clearBrick(uint32_t id);

	uint32_t m_capacity = 0;

	std::atomic<uint32_t> m_next_unused {0};

	std::atomic<uint32_t> m_allocated {0};

	std::atomic<uint64_t> m_free_head;

	struct FreeDeleter {
		void operator()(void* p) const noexcept {
			std::free(p);    // NOLINT(cppcoreguidelines-no-malloc)
		}
	};

	// Plain words reached through std::atomic_ref so the arrays start untouched instead of zeroed by std::atomic
	std::unique_ptr<uint32_t[]> m_next_free;           // NOLINT(modernize-avoid-c-arrays)
	std::unique_ptr<std::atomic<bool>[]> m_is_free;    // NOLINT(modernize-avoid-c-arrays)
	std::unique_ptr<uint32_t[]> m_references;          // NOLINT(modernize-avoid-c-arrays)
	std::unique_ptr<uint8_t[]> m_material;             // NOLINT(modernize-avoid-c-arrays)
	// malloc so no constructor writes it; a slot is cleared or overwritten when allocate hands it out
	std::unique_ptr<BrickOccupancy[], FreeDeleter> m_occupancy;    // NOLINT(modernize-avoid-c-arrays)
};

static_assert(std::atomic_ref<uint32_t>::required_alignment <= alignof(uint32_t), "pool words must be atomic_ref aligned");

static_assert(std::endian::native == std::endian::little, "the brick material layer assumes a little-endian host");

}

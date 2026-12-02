/**
 * @file debris_volume_grid.hpp
 * @author dario
 * @date 01 Dec 2026
 * @brief Hashed grid of the volumes debris collides with
 */

#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <span>
#include <utility>
#include <vector>

namespace physics {

class DebrisVolumeGrid {
public:
	struct Box {
		glm::vec3 min {0.0f};
		glm::vec3 max {0.0f};
	};

	/// Mirrors debris.slang kVolumeCells
	static constexpr uint32_t k_buckets = 1u << 13u;
	static constexpr uint32_t k_max_volumes = 4096;
	static constexpr uint32_t k_max_entries = 1u << 16u;
	/// Power of two so the GPU floors to the same cell
	static constexpr float k_min_cell = 2.0f;
	static constexpr float k_max_coordinate = 1.0e6f;

	// A cell larger than every box lists each volume at most 8 times so growing the cell always ends
	static_assert(k_max_volumes * 8 <= k_max_entries);

	/// Keeps non finite boxes out
	[[nodiscard]]
	static auto accepts(const Box& box) -> bool {
		return glm::all(glm::lessThan(glm::abs(box.min), glm::vec3(k_max_coordinate))) &&
		       glm::all(glm::lessThan(glm::abs(box.max), glm::vec3(k_max_coordinate))) &&
		       glm::all(glm::lessThanEqual(box.min, box.max));
	}

	/// Every box must be accepted and there are at most k_max_volumes
	void build(std::span<const Box> boxes) {
		m_inverse_cell = 1.0f / k_min_cell;
		while (entryBound(boxes) > k_max_entries) {
			m_inverse_cell *= 0.5f;
		}

		m_starts.assign(k_buckets + 1, 0);
		forEachEntry(boxes, [this](uint32_t bucket, uint32_t) { ++m_starts[bucket + 1]; });
		for (uint32_t b = 0; b < k_buckets; ++b) {
			m_starts[b + 1] += m_starts[b];
		}
		m_cursor.assign(m_starts.begin(), m_starts.end() - 1);
		m_entries.resize(m_starts.back());
		forEachEntry(boxes, [this](uint32_t bucket, uint32_t volume) { m_entries[m_cursor[bucket]++] = volume; });
	}

	[[nodiscard]]
	auto inverseCell() const -> float {
		return m_inverse_cell;
	}

	/// k_buckets + 1 offsets into entries
	[[nodiscard]]
	auto starts() const -> std::span<const uint32_t> {
		return m_starts;
	}

	[[nodiscard]]
	auto entries() const -> std::span<const uint32_t> {
		return m_entries;
	}

private:
	[[nodiscard]]
	auto cellOf(const glm::vec3& position) const -> glm::ivec3 {
		return glm::ivec3(glm::floor(position * m_inverse_cell));
	}

	/// Mirrors debris.slang volumeBucket
	[[nodiscard]]
	static auto bucketOf(const glm::ivec3& cell) -> uint32_t {
		return ((static_cast<uint32_t>(cell.x) * 73856093u) ^ (static_cast<uint32_t>(cell.y) * 19349663u) ^
		        (static_cast<uint32_t>(cell.z) * 83492791u)) &
		       (k_buckets - 1u);
	}

	[[nodiscard]]
	auto entryBound(std::span<const Box> boxes) const -> uint64_t {
		uint64_t total = 0;
		for (const Box& box : boxes) {
			const glm::ivec3 span = cellOf(box.max) - cellOf(box.min) + 1;
			total += static_cast<uint64_t>(span.x) * static_cast<uint64_t>(span.y) * static_cast<uint64_t>(span.z);
			if (total > k_max_entries) {
				break;
			}
		}
		return total;
	}

	/// Once per bucket and volume even when two of its cells share the bucket
	template<typename F>
	void forEachEntry(std::span<const Box> boxes, F&& visit) {
		m_last_volume.assign(k_buckets, UINT32_MAX);
		for (uint32_t v = 0; v < boxes.size(); ++v) {
			const glm::ivec3 low = cellOf(boxes[v].min);
			const glm::ivec3 high = cellOf(boxes[v].max);
			for (int32_t z = low.z; z <= high.z; ++z) {
				for (int32_t y = low.y; y <= high.y; ++y) {
					for (int32_t x = low.x; x <= high.x; ++x) {
						const uint32_t bucket = bucketOf({x, y, z});
						if (std::exchange(m_last_volume[bucket], v) != v) {
							visit(bucket, v);
						}
					}
				}
			}
		}
	}

	float m_inverse_cell = 1.0f / k_min_cell;
	std::vector<uint32_t> m_starts;
	std::vector<uint32_t> m_entries;
	std::vector<uint32_t> m_cursor;
	std::vector<uint32_t> m_last_volume;
};

}

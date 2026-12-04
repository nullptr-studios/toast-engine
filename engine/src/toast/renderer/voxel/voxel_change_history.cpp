/// @file voxel_change_history.cpp
/// @author dario
/// @date 21/09/2026

#include "toast/renderer/voxel/voxel_change_history.hpp"

#include <toast/voxel/volume_bounds.hpp>
#include <unordered_map>
#include <utility>

namespace renderer {

namespace {

constexpr size_t k_max_unpublished = 256;

constexpr int k_cell_bricks = 2;

constexpr size_t k_max_regions_per_volume = 128;

void mergePerVolume(std::vector<VoxelRegion>& regions) {
	std::ranges::sort(regions, {}, &VoxelRegion::node_rid);

	size_t merged = 0;
	for (size_t i = 0; i < regions.size(); ++i) {
		if (merged > 0 && regions[merged - 1].node_rid == regions[i].node_rid) {
			regions[merged - 1].min = glm::min(regions[merged - 1].min, regions[i].min);
			regions[merged - 1].max = glm::max(regions[merged - 1].max, regions[i].max);
		} else {
			regions[merged++] = regions[i];
		}
	}
	regions.resize(merged);
}

/// One box per cell of bricks and bigger cells for a large blast
void appendBrickRegions(
    std::vector<VoxelRegion>& out, uint64_t node_rid, const voxel::Volume& volume, std::span<const uint32_t> bricks
) {
	struct Cell {
		glm::ivec3 cell {0};
		glm::ivec3 low {0};
		glm::ivec3 high {0};
	};

	const auto key = [](glm::ivec3 cell) {
		return (static_cast<uint64_t>(cell.x) << 42) | (static_cast<uint64_t>(cell.y) << 21) | static_cast<uint64_t>(cell.z);
	};
	// Sorted by cell and folded so each entry is one cell with the box of its bricks
	const auto fold = [&key](std::vector<Cell>& cells) {
		std::ranges::sort(cells, {}, [&key](const Cell& entry) { return key(entry.cell); });
		size_t folded = 0;
		for (const Cell& entry : cells) {
			if (folded > 0 && cells[folded - 1].cell == entry.cell) {
				cells[folded - 1].low = glm::min(cells[folded - 1].low, entry.low);
				cells[folded - 1].high = glm::max(cells[folded - 1].high, entry.high);
			} else {
				cells[folded++] = entry;
			}
		}
		cells.resize(folded);
	};

	std::vector<Cell> cells(bricks.size());
	for (size_t i = 0; i < bricks.size(); ++i) {
		const glm::ivec3 brick = volume.brickAtIndex(bricks[i]);
		cells[i] = {.cell = brick / k_cell_bricks, .low = brick, .high = brick};
	}
	fold(cells);
	// Bricks are non negative so a cell twice the size holds whole cells of this one, and coarsening folds their boxes
	// instead of sorting every brick again
	while (cells.size() > k_max_regions_per_volume) {
		for (Cell& entry : cells) {
			entry.cell /= 2;
		}
		fold(cells);
	}

	for (const Cell& entry : cells) {
		out.push_back(
		    {.node_rid = node_rid,
				 .min = glm::vec3(entry.low) * voxel::k_brick_size,
				 .max = glm::vec3(entry.high + 1) * voxel::k_brick_size}
		);
	}
}

}

auto VoxelChangeHistory::extend(const VoxelChangeHistory& previous, uint64_t generation, std::vector<VoxelRegion> regions)
    -> VoxelChangeHistory {
	VoxelChangeHistory history;

	const size_t keep = std::min(previous.m_entries.size(), k_max_entries - 1);
	history.m_entries.assign(previous.m_entries.end() - static_cast<std::ptrdiff_t>(keep), previous.m_entries.end());
	history.m_entries.push_back(
	    Entry {.generation = generation, .regions = std::make_shared<const std::vector<VoxelRegion>>(std::move(regions))}
	);
	return history;
}

void VoxelChangeTracker::observe(
    std::span<const TrackedVolume> volumes, const PublishedDims& published_dims, std::vector<VolumeDelta>* deltas
) {
	std::vector<Seen> now;
	now.reserve(volumes.size());
	bool seen_indexed = false;
	std::ptrdiff_t seen_shift = 0;
	if (deltas != nullptr) {
		deltas->assign(volumes.size(), VolumeDelta {});
	}

	for (size_t index = 0; index < volumes.size(); ++index) {
		const TrackedVolume& tracked = volumes[index];
		VolumeDelta scratch;
		VolumeDelta& delta = deltas != nullptr ? (*deltas)[index] : scratch;
		delta.node_rid = tracked.node_rid;

		const voxel::Volume& volume = *tracked.volume;
		const Seen current {
		  .node_rid = tracked.node_rid,
		  .volume_id = volume.id(),
		  .content = volume.revision(),
		  .palette = tracked.palette,
		  .palette_revision = tracked.palette_revision,
		};
		now.push_back(current);

		// New volumes are covered by the caster set of each group
		// The order is mostly stable, so the index shifted by the last insert or removal is tried first
		auto previous = m_seen.end();
		const auto shifted = static_cast<std::ptrdiff_t>(index) + seen_shift;
		if (shifted >= 0 && std::cmp_less(shifted, m_seen.size()) && m_seen[shifted].node_rid == tracked.node_rid) {
			previous = m_seen.begin() + shifted;
		} else {
			constexpr std::ptrdiff_t k_window = 8;
			const auto low = std::max<std::ptrdiff_t>(shifted - k_window, 0);
			const auto high = std::min<std::ptrdiff_t>(shifted + k_window, static_cast<std::ptrdiff_t>(m_seen.size()) - 1);
			for (std::ptrdiff_t i = low; i <= high && previous == m_seen.end(); ++i) {
				if (m_seen[i].node_rid == tracked.node_rid) {
					previous = m_seen.begin() + i;
					seen_shift = i - static_cast<std::ptrdiff_t>(index);
				}
			}
		}
		if (previous == m_seen.end()) {
			if (!seen_indexed) {
				seen_indexed = true;
				m_seen_index.clear();
				m_seen_index.reserve(m_seen.size());
				for (size_t i = 0; i < m_seen.size(); ++i) {
					m_seen_index.emplace_back(m_seen[i].node_rid, i);
				}
				// Ties keep the lowest index first, as the first insert won in the map this replaced
				std::ranges::sort(m_seen_index);
			}
			const auto found = std::ranges::lower_bound(m_seen_index, tracked.node_rid, {}, &std::pair<uint64_t, size_t>::first);
			if (found != m_seen_index.end() && found->first == tracked.node_rid) {
				previous = m_seen.begin() + static_cast<std::ptrdiff_t>(found->second);
				seen_shift = static_cast<std::ptrdiff_t>(found->second) - static_cast<std::ptrdiff_t>(index);
			}
		}
		delta.unknown = previous == m_seen.end();
		if (previous != m_seen.end()) {
			const bool content_changed = previous->content != current.content;
			std::optional<std::span<const uint32_t>> dirty;
			if (content_changed && previous->volume_id == current.volume_id) {
				dirty = volume.dirtyBricksSince(previous->content);
			}

			if (previous->volume_id != current.volume_id || (content_changed && !dirty.has_value())) {
				delta.unknown = true;

				// The old shape may reach further than the new one
				glm::uvec3 dims = volume.brickDims();
				if (const auto old_dims = published_dims ? published_dims(tracked.node_rid) : std::nullopt) {
					dims = glm::max(dims, *old_dims);
				}
				m_unpublished.push_back({.node_rid = tracked.node_rid, .min = glm::vec3(0.0f), .max = voxel::localExtent(dims)});
			} else {
				const bool palette_changed =
				    previous->palette != current.palette || previous->palette_revision != current.palette_revision;
				if (palette_changed) {
					m_unpublished.push_back(
					    {.node_rid = tracked.node_rid, .min = glm::vec3(0.0f), .max = voxel::localExtent(volume.brickDims())}
					);
				}
				if (dirty.has_value() && !dirty->empty()) {
					if (!palette_changed) {
						appendBrickRegions(m_unpublished, tracked.node_rid, volume, *dirty);
					}
					delta.bricks.assign(dirty->begin(), dirty->end());
				}
			}
		}
		volume.discardDirty();
	}
	m_seen = std::move(now);
}

auto VoxelChangeTracker::packed(uint64_t generation) -> VoxelChangeHistory {
	if (m_unpublished.size() > k_max_unpublished) {
		mergePerVolume(m_unpublished);
	}

	m_pending = VoxelChangeHistory::extend(m_published, generation, m_unpublished);
	m_has_pending = true;
	return m_pending;
}

void VoxelChangeTracker::published() {
	if (!m_has_pending) {
		return;
	}
	m_published = std::move(m_pending);
	m_pending = {};
	m_unpublished.clear();
	m_has_pending = false;
}

void VoxelChangeTracker::reset() {
	m_seen.clear();
	m_published = {};
	m_pending = {};
	m_unpublished.clear();
	m_has_pending = false;
}

auto regionsReach(
    const VoxelChangeHistory& history, uint64_t generation, std::span<const VoxelCaster> casters,
    std::span<const FrustumPlanes> views
) -> bool {
	bool reached = false;
	const bool known = history.forEachSince(generation, [&](const VoxelRegion& region) {
		for (const VoxelCaster& caster : casters) {
			if (reached) {
				return;
			}
			if (caster.node_rid != region.node_rid) {
				continue;
			}
			const Box world = transformBox(caster.model, region.min, region.max);
			reached =
			    std::ranges::any_of(views, [&world](const FrustumPlanes& planes) { return boxTouchesLateralFrustum(planes, world); });
		}
	});
	return reached || !known;
}

}

/// @file gi_dirty_boxes.cpp
/// @author dario
/// @date 10/11/2026

#include "toast/renderer/lighting/gi_dirty_boxes.hpp"

#include "toast/renderer/core/vulkan_common.hpp"
#include "toast/renderer/render_frame.hpp"
#include "toast/renderer/voxel/voxel_gpu_storage.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace renderer {

void addDirtyBox(std::vector<glm::vec3>& boxes, size_t max_boxes, glm::vec3 low, glm::vec3 high) {
	if (boxes.size() < 2 * max_boxes) {
		boxes.push_back(low);
		boxes.push_back(high);
		return;
	}
	const auto volume = [](glm::vec3 a, glm::vec3 b) {
		const glm::vec3 size = glm::max(b - a, glm::vec3(0.0f));
		return size.x * size.y * size.z;
	};
	size_t best = 0;
	float best_growth = std::numeric_limits<float>::max();
	for (size_t i = 0; i + 1 < boxes.size(); i += 2) {
		const float growth = volume(glm::min(boxes[i], low), glm::max(boxes[i + 1], high)) - volume(boxes[i], boxes[i + 1]);
		if (growth < best_growth) {
			best_growth = growth;
			best = i;
		}
	}
	boxes[best] = glm::min(boxes[best], low);
	boxes[best + 1] = glm::max(boxes[best + 1], high);
}

void GiDirtyBoxes::gather(const RenderFrame& frame, std::optional<float> motion_threshold) {
	ZoneScoped;
	const auto add = [&](glm::vec3 low, glm::vec3 high) { addDirtyBox(m_boxes, k_max_boxes, low, high); };

	Counts& counts = m_counts;
	const float threshold = std::max(motion_threshold.value_or(0.0f), 0.0f);

	for (const auto& proxy : frame.voxel_instances) {
		if (!motion_threshold.has_value()) {
			break;
		}
		if (proxy.has_previous && proxy.model == proxy.previous_model) {
			continue;
		}
		const glm::vec3 previous = glm::vec3(proxy.previous_model * proxy.inverse_model * glm::vec4(proxy.bounds_center, 1.0f));
		if (proxy.has_previous) {
			const glm::mat3 change = glm::mat3(proxy.model) - glm::mat3(proxy.previous_model);
			const float spread =
			    std::sqrt(glm::dot(change[0], change[0]) + glm::dot(change[1], change[1]) + glm::dot(change[2], change[2]));
			const float scale = std::max(glm::length(glm::vec3(proxy.model[0])), 1e-6f);
			const float motion = glm::distance(proxy.bounds_center, previous) + (spread * proxy.bounds_radius / scale);
			counts.largest_motion = std::max(counts.largest_motion, motion);
			if (motion < threshold) {
				continue;
			}
			++counts.moved;
		} else {
			++counts.appeared;
		}
		const glm::vec3 radius(proxy.bounds_radius);
		add(glm::min(proxy.bounds_center, previous) - radius, glm::max(proxy.bounds_center, previous) + radius);
	}

	bool known = true;
	if (frame.voxel_storage) {
		const uint64_t generation = frame.voxel_storage->generation();
		if (generation != m_region_generation && m_region_generation != 0) {
			const VoxelChangeHistory& history = frame.voxel_storage->changeHistory();
			// A storage brings a few regions against thousands of instances, so only the edited volumes are looked up
			m_models.clear();
			known = history.forEachSince(m_region_generation, [&](const VoxelRegion& region) {
				m_models.push_back({.node_rid = region.node_rid});
			});
			std::ranges::sort(m_models, {}, &EditedModel::node_rid);
			m_models.erase(std::ranges::unique(m_models, {}, &EditedModel::node_rid).begin(), m_models.end());
			const auto lookup = [this](uint64_t node_rid) -> EditedModel* {
				const auto found = std::ranges::lower_bound(m_models, node_rid, {}, &EditedModel::node_rid);
				return found != m_models.end() && found->node_rid == node_rid ? &*found : nullptr;
			};
			if (!m_models.empty()) {
				for (const auto& proxy : frame.voxel_instances) {
					// Regions are in model-local meters like localExtent, which the proxy model already maps to world
					if (EditedModel* edited = lookup(proxy.node_rid); edited != nullptr && !edited->found) {
						edited->model = proxy.model;
						edited->found = true;
					}
				}
			}
			(void)history.forEachSince(m_region_generation, [&](const VoxelRegion& region) {
				const EditedModel* found = lookup(region.node_rid);
				if (found == nullptr || !found->found) {
					return;
				}
				++counts.edits;
				glm::vec3 low(std::numeric_limits<float>::max());
				glm::vec3 high(std::numeric_limits<float>::lowest());
				for (uint32_t corner = 0; corner < 8; ++corner) {
					const glm::vec3 local(
					    (corner & 1) != 0 ? region.max.x : region.min.x,
					    (corner & 2) != 0 ? region.max.y : region.min.y,
					    (corner & 4) != 0 ? region.max.z : region.min.z
					);
					const glm::vec3 world = glm::vec3(found->model * glm::vec4(local, 1.0f));
					low = glm::min(low, world);
					high = glm::max(high, world);
				}
				add(low, high);
			});
		}
		m_region_generation = generation;
	}
	m_known = m_known && known;
	ZoneValue(counts.edits);
}

auto GiDirtyBoxes::take(Counts& counts) -> bool {
	counts = std::exchange(m_counts, Counts {});
	return std::exchange(m_known, true);
}

}

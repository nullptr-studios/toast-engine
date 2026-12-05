/// @file gi_dirty_boxes.hpp
/// @author dario
/// @date 10/11/2026

#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <span>
#include <vector>

namespace renderer {
struct RenderFrame;

/// Appends low then high, or once @p max_boxes are held grows the box that grows least so one blast does not swallow the rest
void addDirtyBox(std::vector<glm::vec3>& boxes, size_t max_boxes, glm::vec3 low, glm::vec3 high);

class GiDirtyBoxes {
public:
	/// Past it every extra region grows the last box
	static constexpr uint32_t k_max_boxes = 64;

	struct Counts {
		uint32_t moved = 0;
		uint32_t appeared = 0;
		uint32_t edits = 0;
		/// Meters including bodies under the motion threshold so physics jitter shows up
		float largest_motion = 0.0f;
	};

	/// Every rendered frame so skipped updates still reach the next one
	/// @param motion_threshold nullopt for edits only when the caller tracks bodies itself
	void gather(const RenderFrame& frame, std::optional<float> motion_threshold);

	/// Low then high per box
	[[nodiscard]]
	auto boxes() const -> std::span<const glm::vec3> {
		return m_boxes;
	}

	/// @return false when edits were lost so the consumer must rebuild everything
	auto take(Counts& counts) -> bool;

	void clear() { m_boxes.clear(); }

private:
	struct EditedModel {
		uint64_t node_rid = 0;
		glm::mat4 model {1.0f};
		bool found = false;
	};

	std::vector<glm::vec3> m_boxes;
	/// Sorted by node rid, only the volumes the new edits touch
	std::vector<EditedModel> m_models;
	Counts m_counts;
	uint64_t m_region_generation = 0;
	bool m_known = true;
};

}

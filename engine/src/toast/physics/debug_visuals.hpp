/**
 * @file debug_visuals.hpp
 * @author Xein
 * @date 24 Nov 2026
 *
 * @brief How the simulation is drawn for the debug parameters
 */

#pragma once
#include <cstdint>
#include <glm/glm.hpp>
#include <span>
#include <toast/export.hpp>
#include <toast/physics/body.hpp>

namespace physics {

[[nodiscard]]
TOAST_API auto debugColor(const Body& body) -> glm::vec4;

#if defined(TOAST_DEV_TOOLS)
struct DebugLegendEntry {
	const char* name;
	const char* meaning;
	glm::vec4 color;
};

/// Every fixed color the world overlays draw, for the Physics window legend
[[nodiscard]]
TOAST_API auto debugLegend() -> std::span<const DebugLegendEntry>;

/// Hue for an island or constraint batch index, neighbouring indices get far apart hues
[[nodiscard]]
TOAST_API auto debugIslandColor(uint32_t index) -> glm::vec4;
#endif

}

/**
 * @file rasterizer.hpp
 * @brief A CPU rasterizer: triangles in, pixels out.
 *
 * Drawing happens in two stages, the same split a GPU makes:
 *
 * 1. Setup (setupBoxes(), setupTestTriangle()) runs once per triangle. It
 *    transforms the corners, clips against the near plane, divides by w and
 *    maps to pixels, and works out the face's color.
 * 2. Raster (rasterize()) runs once per covered pixel. It uses edge functions
 *    to decide which pixels a triangle covers, interpolates depth and color,
 *    and keeps the nearest one.
 *
 * In this version the raster stage runs as a CUDA kernel (cuda_raster.cu)
 * when there's a CUDA device, and rasterize() below is the CPU fallback,
 * unchanged from the software tutorial.
 */

#pragma once

#include "cur/cuda_raster.hpp"
#include "cur/scene.hpp"

#include <glm/glm.hpp>
#include <span>
#include <toast/types.hpp>
#include <vector>

namespace cur {

/// A triangle after setup, in pixel coordinates (origin top left, y down).
struct ScreenTriangle {
	glm::vec2 position[3];    ///< Corners in pixels.
	f32 depth[3];             ///< Depth of each corner, 0 near to 1 far.
	glm::vec3 color[3];       ///< Color of each corner, linear 0..1.
};

/// Color and depth buffers of one frame.
struct Target {
	u32 width = 0;
	u32 height = 0;
	std::vector<u32> color;    ///< 0xAARRGGBB, top row first.
	std::vector<f32> depth;    ///< 1 is the far plane.

	/**
	 * @brief Reallocates both buffers if the size changed.
	 * @param new_width   Width in pixels.
	 * @param new_height  Height in pixels.
	 */
	void resize(u32 new_width, u32 new_height);

	/**
	 * @brief Fills color with one value and depth with 1.
	 * @param clear  The color, linear 0..1.
	 */
	void clear(glm::vec4 clear);
};

/// Packs a 0..1 color into 0xAARRGGBB, opaque.
auto packColor(glm::vec3 color) -> u32;

/**
 * @brief Turns every box into screen triangles (12 per box before clipping; clipping drops what is behind the camera and can
 * split a triangle in two).
 * @param view_projection  Projection times view, OpenGL conventions (depth -1..1).
 * @param boxes            The boxes.
 * @param width            Target width in pixels.
 * @param height           Target height in pixels.
 * @param out              Appended to.
 */
void setupBoxes(
    const glm::mat4& view_projection, std::span<const BoxInstance> boxes, u32 width, u32 height, std::vector<ScreenTriangle>& out
);

/**
 * @brief Adds the red-green-blue test triangle, already in clip space.
 * @param width   Target width in pixels.
 * @param height  Target height in pixels.
 * @param out     Appended to.
 */
void setupTestTriangle(u32 width, u32 height, std::vector<ScreenTriangle>& out);

/**
 * @brief Draws the triangles into the target, depth tested.
 * @param triangles  Output of the setup functions.
 * @param target     Cleared beforehand.
 */
void rasterize(std::span<const ScreenTriangle> triangles, Target& target);

/**
 * @brief Flattens screen triangles into the GPU layout and precomputes their bounding boxes and 1 / area.
 * @param triangles  Output of the setup functions.
 * @param out        Replaced; degenerate triangles are left out.
 */
void toGpu(std::span<const ScreenTriangle> triangles, std::vector<GpuTriangle>& out);

}

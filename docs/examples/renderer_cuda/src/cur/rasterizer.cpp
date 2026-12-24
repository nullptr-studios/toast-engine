/**
 * @file rasterizer.cpp
 * @brief Triangle setup, near-plane clipping and the edge-function rasterizer.
 */

#include "cur/rasterizer.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace cur {

namespace _detail {

/// A corner in clip space, carrying its color through clipping.
struct ClipVertex {
	glm::vec4 position;
	glm::vec3 color;
};

/// The unit cube: 6 faces of 4 corners, with the face normal.
struct Face {
	glm::vec3 normal;
	glm::vec3 corners[4];
};

static auto cubeFaces() -> std::array<Face, 6> {
	std::array<Face, 6> faces {};
	const glm::vec3 normals[6] = {
	  { 1,  0,  0},
    {-1,  0,  0},
    { 0,  1,  0},
    { 0, -1,  0},
    { 0,  0,  1},
    { 0,  0, -1}
	};
	const glm::vec2 corners[4] = {
	  {-1, -1},
    { 1, -1},
    { 1,  1},
    {-1,  1}
	};
	for (int f = 0; f < 6; ++f) {
		const glm::vec3 n = normals[f];
		const glm::vec3 u = glm::abs(n.z) > 0.5F ? glm::vec3(n.z, 0, 0) : glm::vec3(-n.y, n.x, 0);
		const glm::vec3 v = glm::cross(n, u);
		faces[f].normal = n;
		for (int c = 0; c < 4; ++c) {
			faces[f].corners[c] = (n + u * corners[c].x + v * corners[c].y) * 0.5F;
		}
	}
	return faces;
}

//! [sw_clip]
/// Clips a polygon against the near plane (z >= -w in OpenGL clip space). A triangle comes out with 0, 3 or 4 corners.
static auto clipNear(const std::array<ClipVertex, 3>& in, std::array<ClipVertex, 4>& out) -> int {
	int count = 0;
	for (int i = 0; i < 3; ++i) {
		const ClipVertex& a = in[i];
		const ClipVertex& b = in[(i + 1) % 3];
		const f32 da = a.position.z + a.position.w;    // >= 0 means in front of the near plane
		const f32 db = b.position.z + b.position.w;
		if (da >= 0.0F) {
			out[count++] = a;
		}
		if ((da >= 0.0F) != (db >= 0.0F)) {
			// the edge crosses the plane: add the crossing point
			const f32 t = da / (da - db);
			out[count++] = {glm::mix(a.position, b.position, t), glm::mix(a.color, b.color, t)};
		}
	}
	return count;
}

//! [sw_clip]

//! [sw_project]
/// Perspective divide and viewport transform: clip space to pixels, depth to 0..1.
static void toScreen(const ClipVertex& v, u32 width, u32 height, ScreenTriangle& tri, int corner) {
	const glm::vec3 ndc = glm::vec3(v.position) / v.position.w;
	tri.position[corner] = {(ndc.x * 0.5F + 0.5F) * static_cast<f32>(width), (0.5F - ndc.y * 0.5F) * static_cast<f32>(height)};
	tri.depth[corner] = ndc.z * 0.5F + 0.5F;
	tri.color[corner] = v.color;
}

/// Clips one triangle and appends what's left as one or two screen triangles.
static void emit(const std::array<ClipVertex, 3>& corners, u32 width, u32 height, std::vector<ScreenTriangle>& out) {
	std::array<ClipVertex, 4> clipped {};
	const int count = clipNear(corners, clipped);
	// a fan: (0,1,2) and, for a quad, (0,2,3)
	for (int i = 1; i + 1 < count; ++i) {
		ScreenTriangle tri {};
		toScreen(clipped[0], width, height, tri, 0);
		toScreen(clipped[i], width, height, tri, 1);
		toScreen(clipped[i + 1], width, height, tri, 2);
		out.push_back(tri);
	}
}

//! [sw_project]

/// Signed area (times two) of the triangle a, b, p: positive on one side of the edge a-b, negative on the other.
static auto edge(glm::vec2 a, glm::vec2 b, glm::vec2 p) -> f32 {
	return ((b.x - a.x) * (p.y - a.y)) - ((b.y - a.y) * (p.x - a.x));
}

}

using namespace _detail;

void Target::resize(u32 new_width, u32 new_height) {
	if (new_width == width && new_height == height) {
		return;
	}
	width = new_width;
	height = new_height;
	color.assign(static_cast<usize>(width) * height, 0);
	depth.assign(static_cast<usize>(width) * height, 1.0F);
}

void Target::clear(glm::vec4 clear) {
	std::fill(color.begin(), color.end(), packColor(glm::vec3(clear)));
	std::fill(depth.begin(), depth.end(), 1.0F);
}

auto packColor(glm::vec3 color) -> u32 {
	const glm::vec3 c = glm::clamp(color, 0.0F, 1.0F) * 255.0F + 0.5F;
	return 0xFF000000U | (static_cast<u32>(c.r) << 16U) | (static_cast<u32>(c.g) << 8U) | static_cast<u32>(c.b);
}

//! [sw_setup]
void setupBoxes(
    const glm::mat4& view_projection, std::span<const BoxInstance> boxes, u32 width, u32 height, std::vector<ScreenTriangle>& out
) {
	static const std::array<Face, 6> faces = cubeFaces();
	const glm::vec3 light = glm::normalize(glm::vec3(0.4F, 0.3F, 0.85F));
	for (const BoxInstance& box : boxes) {
		const glm::mat4 to_clip = view_projection * box.world;
		for (const Face& face : faces) {
			// flat shading: one color per face, the same formula as the GPU versions' fragment shader
			const glm::vec3 normal = glm::normalize(glm::mat3(box.world) * face.normal);
			const f32 lit = 0.3F + (0.7F * std::max(glm::dot(normal, light), 0.0F));
			const glm::vec3 color = glm::vec3(box.color) * lit;

			ClipVertex quad[4];
			for (int c = 0; c < 4; ++c) {
				quad[c] = {to_clip * glm::vec4(face.corners[c], 1.0F), color};
			}
			emit({quad[0], quad[1], quad[2]}, width, height, out);
			emit({quad[0], quad[2], quad[3]}, width, height, out);
		}
	}
}

//! [sw_setup]

void setupTestTriangle(u32 width, u32 height, std::vector<ScreenTriangle>& out) {
	const std::array<ClipVertex, 3> corners {
	  {
	   {{-0.6F, -0.5F, 0.0F, 1.0F}, {1.0F, 0.3F, 0.2F}},
	   {{0.6F, -0.5F, 0.0F, 1.0F}, {0.2F, 1.0F, 0.3F}},
	   {{0.0F, 0.6F, 0.0F, 1.0F}, {0.2F, 0.4F, 1.0F}},
	   }
	};
	emit(corners, width, height, out);
}

//! [sw_raster]
void rasterize(std::span<const ScreenTriangle> triangles, Target& target) {
	for (const ScreenTriangle& tri : triangles) {
		const glm::vec2 a = tri.position[0];
		const glm::vec2 b = tri.position[1];
		const glm::vec2 c = tri.position[2];
		const f32 area = edge(a, b, c);
		if (std::abs(area) < 1e-6F) {
			continue;    // degenerate: covers no pixels
		}

		// only pixels inside the triangle's bounding box can be covered; clamp it to the target
		const int min_x = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
		const int min_y = std::max(0, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
		const int max_x = std::min(static_cast<int>(target.width) - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
		const int max_y = std::min(static_cast<int>(target.height) - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));

		for (int y = min_y; y <= max_y; ++y) {
			for (int x = min_x; x <= max_x; ++x) {
				const glm::vec2 p(static_cast<f32>(x) + 0.5F, static_cast<f32>(y) + 0.5F);    // pixel center
				// barycentric weights; dividing by the area makes them sum to 1 and fixes the sign for either winding
				const f32 w0 = edge(b, c, p) / area;
				const f32 w1 = edge(c, a, p) / area;
				const f32 w2 = edge(a, b, p) / area;
				if (w0 < 0.0F || w1 < 0.0F || w2 < 0.0F) {
					continue;    // outside one of the edges
				}
				const f32 depth = (w0 * tri.depth[0]) + (w1 * tri.depth[1]) + (w2 * tri.depth[2]);
				const usize index = (static_cast<usize>(y) * target.width) + static_cast<usize>(x);
				if (depth < 0.0F || depth >= target.depth[index]) {
					continue;    // behind what's already there (or past the far plane)
				}
				target.depth[index] = depth;
				target.color[index] = packColor((w0 * tri.color[0]) + (w1 * tri.color[1]) + (w2 * tri.color[2]));
			}
		}
	}
}

//! [sw_raster]

//! [cu_to_gpu]
void toGpu(std::span<const ScreenTriangle> triangles, std::vector<GpuTriangle>& out) {
	out.clear();
	for (const ScreenTriangle& tri : triangles) {
		const f32 area = edge(tri.position[0], tri.position[1], tri.position[2]);
		if (std::abs(area) < 1e-6F) {
			continue;
		}
		GpuTriangle& g = out.emplace_back();
		for (int i = 0; i < 3; ++i) {
			g.x[i] = tri.position[i].x;
			g.y[i] = tri.position[i].y;
			g.depth[i] = tri.depth[i];
			g.r[i] = tri.color[i].r;
			g.g[i] = tri.color[i].g;
			g.b[i] = tri.color[i].b;
		}
		g.min_x = std::min({g.x[0], g.x[1], g.x[2]});
		g.min_y = std::min({g.y[0], g.y[1], g.y[2]});
		g.max_x = std::max({g.x[0], g.x[1], g.x[2]});
		g.max_y = std::max({g.y[0], g.y[1], g.y[2]});
		g.inv_area = 1.0F / area;
	}
}

//! [cu_to_gpu]

}

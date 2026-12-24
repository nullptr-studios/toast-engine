/**
 * @file debug_draw.cpp
 * @brief Turns every debug shape into line segments.
 */

#include "glr/debug_draw.hpp"

#include <algorithm>
#include <cmath>
#include <glm/gtc/constants.hpp>
#include <toast/time.hpp>

namespace glr {

namespace _detail {

/// Round shapes with Style::segments left at 0 get this many pieces per circle.
constexpr u32 default_segments = 24;

static auto segmentsOf(const toast::debug::Style& style) -> u32 {
	return style.segments > 0 ? style.segments : default_segments;
}

/// Any unit vector perpendicular to `n`.
static auto perpendicular(glm::vec3 n) -> glm::vec3 {
	const glm::vec3 other = std::abs(n.z) < 0.9F ? glm::vec3(0.0F, 0.0F, 1.0F) : glm::vec3(1.0F, 0.0F, 0.0F);
	return glm::normalize(glm::cross(n, other));
}

/// The 12 edges of a cube, as pairs of corner indices; corner bit 0 is x, bit 1 y, bit 2 z.
constexpr int cube_edges[12][2] = {
  {0, 1},
  {2, 3},
  {4, 5},
  {6, 7},
  {0, 2},
  {1, 3},
  {4, 6},
  {5, 7},
  {0, 4},
  {1, 5},
  {2, 6},
  {3, 7}
};

}

using namespace _detail;

auto DebugDraw::begin(const toast::debug::Style& style) -> Batch& {
	Batch& batch = m_batches.emplace_back();
	batch.depth_test = style.depth_test;
	batch.expires = style.duration > 0.0F ? Time::uptime() + style.duration : 0.0;
	return batch;
}

void DebugDraw::segment(Batch& batch, glm::vec3 a, glm::vec3 b, glm::vec4 color) {
	batch.vertices.push_back({a, color});
	batch.vertices.push_back({b, color});
}

void DebugDraw::circle(Batch& batch, glm::vec3 center, glm::vec3 u, glm::vec3 v, f32 radius, glm::vec4 color, u32 segments) {
	glm::vec3 previous = center + u * radius;
	for (u32 i = 1; i <= segments; ++i) {
		const f32 angle = glm::two_pi<f32>() * static_cast<f32>(i) / static_cast<f32>(segments);
		const glm::vec3 next = center + (u * std::cos(angle) + v * std::sin(angle)) * radius;
		segment(batch, previous, next, color);
		previous = next;
	}
}

void DebugDraw::line(glm::vec3 a, glm::vec3 b, glm::vec4 color, const toast::debug::Style& style) {
	const std::scoped_lock lock(m_mutex);
	segment(begin(style), a, b, color);
}

void DebugDraw::arrow(glm::vec3 from, glm::vec3 to, glm::vec4 color, f32 head_size, const toast::debug::Style& style) {
	const std::scoped_lock lock(m_mutex);
	Batch& batch = begin(style);
	segment(batch, from, to, color);
	const glm::vec3 delta = to - from;
	if (glm::length(delta) <= 0.0F) {
		return;
	}
	const glm::vec3 dir = glm::normalize(delta);
	const glm::vec3 u = perpendicular(dir);
	const glm::vec3 v = glm::cross(dir, u);
	const glm::vec3 base = to - dir * head_size;
	for (const glm::vec3 side : {u, -u, v, -v}) {
		segment(batch, to, base + side * (head_size * 0.5F), color);
	}
}

void DebugDraw::box(const glm::mat4& transform, glm::vec4 color, const toast::debug::Style& style) {
	const std::scoped_lock lock(m_mutex);
	Batch& batch = begin(style);
	glm::vec3 corners[8];
	for (int i = 0; i < 8; ++i) {
		const glm::vec3 local((i & 1) != 0 ? 0.5F : -0.5F, (i & 2) != 0 ? 0.5F : -0.5F, (i & 4) != 0 ? 0.5F : -0.5F);
		corners[i] = glm::vec3(transform * glm::vec4(local, 1.0F));
	}
	for (const auto& edge : cube_edges) {
		segment(batch, corners[edge[0]], corners[edge[1]], color);
	}
}

void DebugDraw::sphere(glm::vec3 center, f32 radius, glm::vec4 color, const toast::debug::Style& style) {
	const std::scoped_lock lock(m_mutex);
	Batch& batch = begin(style);
	const u32 segments = segmentsOf(style);
	circle(batch, center, {1, 0, 0}, {0, 1, 0}, radius, color, segments);
	circle(batch, center, {0, 1, 0}, {0, 0, 1}, radius, color, segments);
	circle(batch, center, {1, 0, 0}, {0, 0, 1}, radius, color, segments);
}

void DebugDraw::capsule(const glm::mat4& transform, f32 radius, f32 height, glm::vec4 color, const toast::debug::Style& style) {
	const std::scoped_lock lock(m_mutex);
	Batch& batch = begin(style);
	const u32 segments = segmentsOf(style);
	// local Z is the capsule's axis; height is the full length, caps included
	const glm::vec3 center(transform[3]);
	const glm::vec3 x = glm::normalize(glm::vec3(transform[0]));
	const glm::vec3 y = glm::normalize(glm::vec3(transform[1]));
	const glm::vec3 z = glm::normalize(glm::vec3(transform[2]));
	const f32 half = std::max(height * 0.5F - radius, 0.0F);
	const glm::vec3 top = center + z * half;
	const glm::vec3 bottom = center - z * half;
	circle(batch, top, x, y, radius, color, segments);
	circle(batch, bottom, x, y, radius, color, segments);
	for (const glm::vec3 side : {x, -x, y, -y}) {
		segment(batch, top + side * radius, bottom + side * radius, color);
	}
	circle(batch, center, x, z, radius + half, color, segments);
	circle(batch, center, y, z, radius + half, color, segments);
}

void DebugDraw::cone(
    glm::vec3 apex, glm::vec3 direction, f32 length, f32 half_angle_degrees, glm::vec4 color, const toast::debug::Style& style
) {
	const std::scoped_lock lock(m_mutex);
	Batch& batch = begin(style);
	const glm::vec3 dir = glm::normalize(direction);
	const glm::vec3 u = perpendicular(dir);
	const glm::vec3 v = glm::cross(dir, u);
	const glm::vec3 base = apex + dir * length;
	const f32 radius = length * std::tan(glm::radians(half_angle_degrees));
	circle(batch, base, u, v, radius, color, segmentsOf(style));
	for (const glm::vec3 side : {u, -u, v, -v}) {
		segment(batch, apex, base + side * radius, color);
	}
}

void DebugDraw::frustum(const glm::mat4& view_projection, glm::vec4 color, const toast::debug::Style& style) {
	const std::scoped_lock lock(m_mutex);
	Batch& batch = begin(style);
	// the interface doesn't say which depth range the matrix uses; we assume ours (OpenGL, -1..1)
	const glm::mat4 inverse = glm::inverse(view_projection);
	glm::vec3 corners[8];
	for (int i = 0; i < 8; ++i) {
		const glm::vec4 ndc((i & 1) != 0 ? 1.0F : -1.0F, (i & 2) != 0 ? 1.0F : -1.0F, (i & 4) != 0 ? 1.0F : -1.0F, 1.0F);
		const glm::vec4 world = inverse * ndc;
		corners[i] = glm::vec3(world) / world.w;
	}
	for (const auto& edge : cube_edges) {
		segment(batch, corners[edge[0]], corners[edge[1]], color);
	}
}

void DebugDraw::axes(const glm::mat4& transform, f32 size, const toast::debug::Style& style) {
	const std::scoped_lock lock(m_mutex);
	Batch& batch = begin(style);
	const glm::vec3 origin(transform[3]);
	segment(batch, origin, origin + glm::normalize(glm::vec3(transform[0])) * size, toast::debug::red);
	segment(batch, origin, origin + glm::normalize(glm::vec3(transform[1])) * size, toast::debug::green);
	segment(batch, origin, origin + glm::normalize(glm::vec3(transform[2])) * size, toast::debug::blue);
}

// No font, texture or mesh loading in a tutorial renderer.
void DebugDraw::
    text(glm::vec3 /*position*/, std::string_view /*text*/, glm::vec4 /*color*/, const toast::debug::Style& /*style*/) { }

void DebugDraw::billboard(
    glm::vec3 /*position*/, f32 /*size*/, toast::UID /*texture*/, glm::vec4 /*tint*/, const toast::debug::Style& /*style*/
) { }

void DebugDraw::
    mesh(toast::UID /*mesh*/, const glm::mat4& /*transform*/, glm::vec4 /*tint*/, const toast::debug::Style& /*style*/) { }

auto DebugDraw::take(f64 now) -> DebugLines {
	DebugLines lines;
	const std::scoped_lock lock(m_mutex);
	for (const Batch& batch : m_batches) {
		auto& into = batch.depth_test ? lines.depth_tested : lines.on_top;
		into.insert(into.end(), batch.vertices.begin(), batch.vertices.end());
	}
	// one-frame shapes go now; timed ones stay until their time is up
	std::erase_if(m_batches, [now](const Batch& batch) { return batch.expires <= now; });
	return lines;
}

}

/**
 * @file debug_draw.hpp
 * @brief DebugDraw, our implementation of the engine's `toast.debug_draw` service.
 *
 * Gameplay code calls `toast::debug::line(...)`, `toast::debug::box(...)` and
 * friends. Those free functions look up `toast::debug::IDebugDraw` in the
 * service registry and do nothing when nobody provides it. Providing it is
 * what turns them on, and the editor draws its gizmo and ruler through it too.
 *
 * Everything becomes colored line segments here. `fill` is ignored, and text,
 * billboards and meshes draw nothing.
 */

#pragma once

#include <glm/glm.hpp>
#include <mutex>
#include <toast/debug/draw.hpp>
#include <vector>

namespace glr {

/// One end of a debug line, as the line shader reads it.
struct LineVertex {
	glm::vec3 position {0.0F};
	glm::vec4 color {1.0F};
};

/// The lines to draw this frame, split by whether they're depth tested.
struct DebugLines {
	std::vector<LineVertex> depth_tested;
	std::vector<LineVertex> on_top;
};

class DebugDraw final : public toast::debug::IDebugDraw {
public:
	void line(glm::vec3 a, glm::vec3 b, glm::vec4 color, const toast::debug::Style& style) override;
	void arrow(glm::vec3 from, glm::vec3 to, glm::vec4 color, f32 head_size, const toast::debug::Style& style) override;
	void box(const glm::mat4& transform, glm::vec4 color, const toast::debug::Style& style) override;
	void sphere(glm::vec3 center, f32 radius, glm::vec4 color, const toast::debug::Style& style) override;
	void capsule(const glm::mat4& transform, f32 radius, f32 height, glm::vec4 color, const toast::debug::Style& style) override;
	void cone(
	    glm::vec3 apex, glm::vec3 direction, f32 length, f32 half_angle_degrees, glm::vec4 color, const toast::debug::Style& style
	) override;
	void frustum(const glm::mat4& view_projection, glm::vec4 color, const toast::debug::Style& style) override;
	void axes(const glm::mat4& transform, f32 size, const toast::debug::Style& style) override;
	void text(glm::vec3 position, std::string_view text, glm::vec4 color, const toast::debug::Style& style) override;
	void billboard(glm::vec3 position, f32 size, toast::UID texture, glm::vec4 tint, const toast::debug::Style& style) override;
	void mesh(toast::UID mesh, const glm::mat4& transform, glm::vec4 tint, const toast::debug::Style& style) override;

	/**
	 * @brief Returns this frame's lines and forgets the one-frame ones.
	 * @param now  `Time::uptime()`; shapes whose duration has run out are dropped.
	 * @return The lines to draw.
	 */
	auto take(f64 now) -> DebugLines;

private:
	/// A batch of segments (pairs of vertices) that share a style.
	struct Batch {
		std::vector<LineVertex> vertices;
		bool depth_test = true;
		f64 expires = 0.0;    ///< Uptime after which it's dropped; 0 means after the next take().
	};

	/// Starts a batch for one shape and returns it to append segments to. Hold m_mutex.
	auto begin(const toast::debug::Style& style) -> Batch&;
	/// Appends the segment a-b to a batch.
	static void segment(Batch& batch, glm::vec3 a, glm::vec3 b, glm::vec4 color);
	/// Appends a circle of `segments` pieces around `center` in the plane spanned by u and v.
	static void circle(Batch& batch, glm::vec3 center, glm::vec3 u, glm::vec3 v, f32 radius, glm::vec4 color, u32 segments);

	// any thread can call the free functions, so every entry point locks
	std::mutex m_mutex;
	std::vector<Batch> m_batches;
};

}

/**
 * @file gizmo_pass.cpp
 * @brief GizmoPass: the transform gizmo as wide lines and shaded triangles, tested against the scene depth.
 *
 * The shaders are gizmo.slang from mafia-voxels, line for line where GLSL
 * allows it, so the two renderers draw the same gizmo.
 */

#include "edr/gizmo_pass.hpp"

#if EDR_HAS_EDITOR

#include <algorithm>
#include <array>
#include <cstddef>
#include <glm/gtc/type_ptr.hpp>

namespace edr {

namespace _detail {

//! [gizmo_shaders]
// Shared by both programs: the hidden draw keeps two pixel diagonals out of
// every four and fades to 60%, so a gizmo inside a wall still shows, clearly behind it.
#define EDR_GIZMO_COMMON                                                       \
	"uniform float u_occluded;\n"                                                \
	"bool stippledOut(vec2 pixel) {\n"                                           \
	"    return u_occluded > 0.5 && ((int(pixel.x) + int(pixel.y)) % 4) >= 2;\n" \
	"}\n"                                                                        \
	"float occludedAlpha() { return u_occluded > 0.5 ? 0.6 : 1.0; }\n"

// Every line arrives as the six corners of a quad. Each corner knows both ends,
// so the vertex shader can project them and push the corner out sideways by
// half the width, in pixels, whatever the distance.
constexpr const char* line_vs = R"(#version 330 core
layout(location = 0) in vec3 a_a;
layout(location = 1) in vec3 a_b;
layout(location = 2) in vec4 a_color;
layout(location = 3) in vec4 a_params;    // x end (0 start, 1 end), y side (-1 or 1), z width in pixels, w 1 when dotted
uniform mat4 u_view_projection;
uniform vec2 u_viewport;
out vec4 v_color;
noperspective out vec2 v_local;           // x pixels along the line from its start, y pixels across from its center
flat out vec2 v_style;                    // x half width in pixels, y 1 when dotted

const float k_edge_softness = 1.0;
const float k_min_clip_w = 1e-4;

// moves a clip-space end in front of the eye so it can be divided by w
vec4 clipToEye(vec4 self, vec4 other) {
    if (self.w >= k_min_clip_w) return self;
    return mix(self, other, (k_min_clip_w - self.w) / (other.w - self.w));
}

void main() {
    v_color = a_color;
    vec4 clip_a = u_view_projection * vec4(a_a, 1.0);
    vec4 clip_b = u_view_projection * vec4(a_b, 1.0);
    if (clip_a.w < k_min_clip_w && clip_b.w < k_min_clip_w) {
        // all behind the eye: every corner on one point, nothing rasterizes
        gl_Position = vec4(2.0, 2.0, 0.0, 1.0);
        v_local = vec2(0.0);
        v_style = vec2(0.0);
        return;
    }
    clip_a = clipToEye(clip_a, clip_b);
    clip_b = clipToEye(clip_b, clip_a);

    vec2 half_viewport = u_viewport * 0.5;
    vec2 screen_a = clip_a.xy / clip_a.w * half_viewport;
    vec2 screen_b = clip_b.xy / clip_b.w * half_viewport;
    vec2 delta = screen_b - screen_a;
    float len = length(delta);
    vec2 dir = len > 1e-4 ? delta / len : vec2(1.0, 0.0);
    vec2 across = vec2(-dir.y, dir.x);

    float half_width = max(a_params.z * 0.5, 0.5);
    float side_reach = half_width + k_edge_softness;
    bool at_end = a_params.x > 0.5;
    float side = a_params.y;

    // square caps half the width long, so ring segments meet without gaps
    vec2 offset = across * side * side_reach + dir * (at_end ? half_width : -half_width);
    vec4 clip = at_end ? clip_b : clip_a;
    clip.xy += offset / half_viewport * clip.w;

    gl_Position = clip;
    v_local = vec2(at_end ? len + half_width : -half_width, side * side_reach);
    v_style = vec2(half_width, a_params.w);
}
)";

constexpr const char* line_fs = "#version 330 core\n" EDR_GIZMO_COMMON R"(
in vec4 v_color;
noperspective in vec2 v_local;
flat in vec2 v_style;
out vec4 o_color;

const float k_edge_softness = 1.0;
const float k_dash_on = 6.0;
const float k_dash_period = 10.0;

void main() {
    if (stippledOut(gl_FragCoord.xy)) discard;
    if (v_style.y > 0.5 && mod(v_local.x, k_dash_period) >= k_dash_on) discard;
    // full inside the width, fading to nothing over the outer pixel
    float coverage = clamp(v_style.x + k_edge_softness * 0.5 - abs(v_local.y), 0.0, 1.0);
    vec4 color = v_color;
    color.a *= coverage * occludedAlpha();
    if (color.a <= 0.0) discard;
    o_color = color;
}
)";

constexpr const char* triangle_vs = R"(#version 330 core
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec4 a_color;
uniform mat4 u_view_projection;
out vec3 v_world;
flat out vec3 v_normal;
flat out vec4 v_color;
void main() {
    gl_Position = u_view_projection * vec4(a_position, 1.0);
    v_world = a_position;
    v_normal = a_normal;
    v_color = a_color;
}
)";

constexpr const char* triangle_fs = "#version 330 core\n" EDR_GIZMO_COMMON R"(
uniform vec4 u_eye;        // xyz camera position, w 1 when orthographic
uniform vec4 u_forward;    // xyz camera forward
in vec3 v_world;
flat in vec3 v_normal;
flat in vec4 v_color;
out vec4 o_color;
void main() {
    if (stippledOut(gl_FragCoord.xy)) discard;
    vec3 view_dir = u_eye.w > 0.5 ? normalize(u_forward.xyz) : normalize(v_world - u_eye.xyz);
    vec3 normal = v_normal;
    // a plane square seen from behind lights like its front
    if (dot(normal, -view_dir) < 0.0) normal = -normal;
    float shade = 0.55 + 0.45 * clamp(dot(normal, -view_dir), 0.0, 1.0);
    vec4 color = v_color;
    color.rgb *= shade;
    color.a *= occludedAlpha();
    o_color = color;
}
)";

#undef EDR_GIZMO_COMMON
//! [gizmo_shaders]

/// (end, side) of the two triangles that make a line's quad.
constexpr std::array<glm::vec2, 6> quad_corners {
  glm::vec2 {0.0F, -1.0F},
  glm::vec2 {1.0F, -1.0F},
  glm::vec2 {1.0F,  1.0F},
  glm::vec2 {0.0F, -1.0F},
  glm::vec2 {1.0F,  1.0F},
  glm::vec2 {0.0F,  1.0F},
};

static auto finite(glm::vec3 v) -> bool {
	return !glm::any(glm::isnan(v)) && !glm::any(glm::isinf(v));
}

/// Points float attribute `slot` at `count` floats of `offset` in a vertex of `stride` bytes.
static void attribute(GLuint slot, GLint count, GLsizei stride, std::size_t offset) {
	gl.EnableVertexAttribArray(slot);
	gl.VertexAttribPointer(slot, count, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offset));
}

}

using namespace _detail;

GizmoPass::~GizmoPass() {
	destroy();
}

auto GizmoPass::create() -> bool {
	m_created = true;
	m_line_program = linkProgram(line_vs, line_fs);
	m_triangle_program = linkProgram(triangle_vs, triangle_fs);
	if (m_line_program == 0 || m_triangle_program == 0) {
		return false;
	}
	m_line_view_projection = gl.GetUniformLocation(m_line_program, "u_view_projection");
	m_line_viewport = gl.GetUniformLocation(m_line_program, "u_viewport");
	m_line_occluded = gl.GetUniformLocation(m_line_program, "u_occluded");
	m_triangle_view_projection = gl.GetUniformLocation(m_triangle_program, "u_view_projection");
	m_triangle_eye = gl.GetUniformLocation(m_triangle_program, "u_eye");
	m_triangle_forward = gl.GetUniformLocation(m_triangle_program, "u_forward");
	m_triangle_occluded = gl.GetUniformLocation(m_triangle_program, "u_occluded");

	constexpr auto line_stride = static_cast<GLsizei>(sizeof(LineVertex));
	gl.GenVertexArrays(1, &m_line_vao);
	gl.BindVertexArray(m_line_vao);
	gl.GenBuffers(1, &m_line_buffer);
	gl.BindBuffer(GL_ARRAY_BUFFER, m_line_buffer);
	attribute(0, 3, line_stride, offsetof(LineVertex, a));
	attribute(1, 3, line_stride, offsetof(LineVertex, b));
	attribute(2, 4, line_stride, offsetof(LineVertex, color));
	attribute(3, 4, line_stride, offsetof(LineVertex, params));

	constexpr auto triangle_stride = static_cast<GLsizei>(sizeof(TriangleVertex));
	gl.GenVertexArrays(1, &m_triangle_vao);
	gl.BindVertexArray(m_triangle_vao);
	gl.GenBuffers(1, &m_triangle_buffer);
	gl.BindBuffer(GL_ARRAY_BUFFER, m_triangle_buffer);
	attribute(0, 3, triangle_stride, offsetof(TriangleVertex, position));
	attribute(1, 3, triangle_stride, offsetof(TriangleVertex, normal));
	attribute(2, 4, triangle_stride, offsetof(TriangleVertex, color));

	gl.BindVertexArray(0);
	return true;
}

void GizmoPass::destroy() {
	if (!m_created) {
		return;
	}
	m_created = false;
	gl.DeleteProgram(m_line_program);
	gl.DeleteProgram(m_triangle_program);
	const GLuint buffers[] = {m_line_buffer, m_triangle_buffer};
	gl.DeleteBuffers(2, buffers);
	const GLuint arrays[] = {m_line_vao, m_triangle_vao};
	gl.DeleteVertexArrays(2, arrays);
	m_line_program = m_triangle_program = 0;
	m_line_buffer = m_triangle_buffer = m_line_vao = m_triangle_vao = 0;
}

//! [gizmo_draw]
void GizmoPass::draw(const Camera& camera, const editor::GizmoDrawList& list) {
	// 1. lines: six corners each; zero-width or broken ones are skipped
	m_lines.clear();
	for (const editor::GizmoLine& line : list.lines) {
		if (!finite(line.a) || !finite(line.b) || !(line.width_px > 0.0F)) {
			continue;
		}
		for (const glm::vec2& corner : quad_corners) {
			m_lines.push_back({
			  line.a, line.b, line.color, {corner.x, corner.y, line.width_px, line.dotted ? 1.0F : 0.0F}
			});
		}
	}

	// 2. triangles, farthest first: we write no depth, so drawing back to front
	//    is what keeps a cube's far faces under its near ones
	m_order.clear();
	for (usize i = 0; i < list.triangles.size(); ++i) {
		const editor::GizmoTriangle& t = list.triangles[i];
		const glm::vec3 to_centre = (t.a + t.b + t.c) / 3.0F - camera.eye;
		m_order.emplace_back(camera.orthographic ? glm::dot(to_centre, camera.forward) : glm::dot(to_centre, to_centre), i);
	}
	std::stable_sort(m_order.begin(), m_order.end(), [](const auto& l, const auto& r) { return l.first > r.first; });
	m_triangles.clear();
	for (const auto& [depth, index] : m_order) {
		const editor::GizmoTriangle& t = list.triangles[index];
		m_triangles.push_back({t.a, t.normal, t.color});
		m_triangles.push_back({t.b, t.normal, t.color});
		m_triangles.push_back({t.c, t.normal, t.color});
	}
	if (m_lines.empty() && m_triangles.empty()) {
		return;
	}

	gl.BindBuffer(GL_ARRAY_BUFFER, m_line_buffer);
	gl.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_lines.size() * sizeof(LineVertex)), m_lines.data(), GL_STREAM_DRAW);
	gl.BindBuffer(GL_ARRAY_BUFFER, m_triangle_buffer);
	gl.BufferData(
	    GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_triangles.size() * sizeof(TriangleVertex)), m_triangles.data(), GL_STREAM_DRAW
	);

	gl.UseProgram(m_line_program);
	gl.UniformMatrix4fv(m_line_view_projection, 1, GL_FALSE, glm::value_ptr(camera.view_projection));
	gl.Uniform2f(m_line_viewport, camera.viewport.x, camera.viewport.y);
	gl.UseProgram(m_triangle_program);
	gl.UniformMatrix4fv(m_triangle_view_projection, 1, GL_FALSE, glm::value_ptr(camera.view_projection));
	gl.Uniform4f(m_triangle_eye, camera.eye.x, camera.eye.y, camera.eye.z, camera.orthographic ? 1.0F : 0.0F);
	gl.Uniform4f(m_triangle_forward, camera.forward.x, camera.forward.y, camera.forward.z, 0.0F);

	// 3. test against the scene's depth but never write it, and blend: faded axes are translucent
	gl.Enable(GL_DEPTH_TEST);
	gl.DepthMask(GL_FALSE);
	gl.Enable(GL_BLEND);
	gl.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	const auto pass = [&](GLenum depth_func, f32 occluded) {
		gl.DepthFunc(depth_func);
		gl.UseProgram(m_line_program);
		gl.Uniform1f(m_line_occluded, occluded);
		gl.BindVertexArray(m_line_vao);
		gl.DrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(m_lines.size()));
		gl.UseProgram(m_triangle_program);
		gl.Uniform1f(m_triangle_occluded, occluded);
		gl.BindVertexArray(m_triangle_vao);
		gl.DrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(m_triangles.size()));
	};
	// behind the scene first, then in front; within each, lines under the heads and squares
	pass(GL_GREATER, 1.0F);
	pass(GL_LEQUAL, 0.0F);

	gl.DepthFunc(GL_LESS);
	gl.DepthMask(GL_TRUE);
	gl.Disable(GL_BLEND);
	gl.BindVertexArray(0);
}

//! [gizmo_draw]

}

#endif

/**
 * @file renderer.cpp
 * @brief Shaders, buffers and draw calls.
 */

#include "glr/renderer.hpp"

#include <array>
#include <cstddef>
#include <glm/gtc/type_ptr.hpp>
#include <string>
#include <toast/log.hpp>

namespace glr {

namespace _detail {

//! [shader_triangle]
// The triangle makes its own corners from gl_VertexID, so it needs no vertex buffer at all.
constexpr const char* triangle_vs = R"(#version 330 core
const vec2 corners[3] = vec2[](vec2(-0.6, -0.5), vec2(0.6, -0.5), vec2(0.0, 0.6));
const vec3 colors[3] = vec3[](vec3(1.0, 0.3, 0.2), vec3(0.2, 1.0, 0.3), vec3(0.2, 0.4, 1.0));
out vec3 v_color;
void main() {
    v_color = colors[gl_VertexID];
    gl_Position = vec4(corners[gl_VertexID], 0.0, 1.0);
}
)";

constexpr const char* triangle_fs = R"(#version 330 core
in vec3 v_color;
out vec4 o_color;
void main() {
    o_color = vec4(v_color, 1.0);
}
)";
//! [shader_triangle]

//! [shader_box]
// a_world takes four attribute slots (2 to 5), one per column. It and a_color advance once per instance.
constexpr const char* box_vs = R"(#version 330 core
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in mat4 a_world;
layout(location = 6) in vec4 a_color;
uniform mat4 u_view_projection;
out vec3 v_normal;
out vec3 v_color;
void main() {
    v_normal = mat3(a_world) * a_normal;
    v_color = a_color.rgb;
    gl_Position = u_view_projection * a_world * vec4(a_position, 1.0);
}
)";

// One fixed light from above and a little to the side, plus a floor of ambient so no face goes black.
constexpr const char* box_fs = R"(#version 330 core
in vec3 v_normal;
in vec3 v_color;
out vec4 o_color;
void main() {
    vec3 light = normalize(vec3(0.4, 0.3, 0.85));
    float lit = 0.3 + 0.7 * max(dot(normalize(v_normal), light), 0.0);
    o_color = vec4(v_color * lit, 1.0);
}
)";
//! [shader_box]

constexpr const char* line_vs = R"(#version 330 core
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec4 a_color;
uniform mat4 u_view_projection;
out vec4 v_color;
void main() {
    v_color = a_color;
    gl_Position = u_view_projection * vec4(a_position, 1.0);
}
)";

constexpr const char* line_fs = R"(#version 330 core
in vec4 v_color;
out vec4 o_color;
void main() {
    o_color = v_color;
}
)";

//! [compile]
static auto compile(GLenum stage, const char* source) -> GLuint {
	const GLuint shader = gl.CreateShader(stage);
	gl.ShaderSource(shader, 1, &source, nullptr);
	gl.CompileShader(shader);
	GLint ok = 0;
	gl.GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (ok == 0) {
		std::string log(1024, '\0');
		gl.GetShaderInfoLog(shader, static_cast<GLsizei>(log.size()), nullptr, log.data());
		TOAST_ERROR("OpenGL", "shader didn't compile: {}", log.c_str());
		gl.DeleteShader(shader);
		return 0;
	}
	return shader;
}

static auto link(const char* vertex_source, const char* fragment_source) -> GLuint {
	const GLuint vs = compile(GL_VERTEX_SHADER, vertex_source);
	const GLuint fs = compile(GL_FRAGMENT_SHADER, fragment_source);
	if (vs == 0 || fs == 0) {
		gl.DeleteShader(vs);
		gl.DeleteShader(fs);
		return 0;
	}
	const GLuint program = gl.CreateProgram();
	gl.AttachShader(program, vs);
	gl.AttachShader(program, fs);
	gl.LinkProgram(program);
	// the program keeps the compiled code; the shader objects can go
	gl.DeleteShader(vs);
	gl.DeleteShader(fs);
	GLint ok = 0;
	gl.GetProgramiv(program, GL_LINK_STATUS, &ok);
	if (ok == 0) {
		std::string log(1024, '\0');
		gl.GetProgramInfoLog(program, static_cast<GLsizei>(log.size()), nullptr, log.data());
		TOAST_ERROR("OpenGL", "program didn't link: {}", log.c_str());
		gl.DeleteProgram(program);
		return 0;
	}
	return program;
}

//! [compile]

//! [cube_mesh]
struct MeshVertex {
	glm::vec3 position;
	glm::vec3 normal;
};

// 4 corners per face so every face gets its own flat normal: 24 vertices, 36 indices.
static auto cubeVertices() -> std::array<MeshVertex, 24> {
	std::array<MeshVertex, 24> vertices {};
	const glm::vec3 normals[6] = {
	  { 1,  0,  0},
    {-1,  0,  0},
    { 0,  1,  0},
    { 0, -1,  0},
    { 0,  0,  1},
    { 0,  0, -1}
	};
	for (int face = 0; face < 6; ++face) {
		const glm::vec3 n = normals[face];
		// two axes across the face, chosen so (u, v, n) is right-handed and the corners wind counter-clockwise
		const glm::vec3 u = glm::abs(n.z) > 0.5F ? glm::vec3(n.z, 0, 0) : glm::vec3(-n.y, n.x, 0);
		const glm::vec3 v = glm::cross(n, u);
		const glm::vec2 corners[4] = {
		  {-1, -1},
      { 1, -1},
      { 1,  1},
      {-1,  1}
		};
		for (int c = 0; c < 4; ++c) {
			vertices[(face * 4) + c] = {(n + u * corners[c].x + v * corners[c].y) * 0.5F, n};
		}
	}
	return vertices;
}

static auto cubeIndices() -> std::array<GLushort, 36> {
	std::array<GLushort, 36> indices {};
	for (int face = 0; face < 6; ++face) {
		const auto base = static_cast<GLushort>(face * 4);
		const GLushort quad[6] = {0, 1, 2, 0, 2, 3};
		for (int i = 0; i < 6; ++i) {
			indices[(face * 6) + i] = static_cast<GLushort>(base + quad[i]);
		}
	}
	return indices;
}

//! [cube_mesh]

}

using namespace _detail;

Renderer::~Renderer() {
	destroy();
}

auto Renderer::create() -> bool {
	TOAST_INFO(
	    "OpenGL",
	    "{} on {}",
	    reinterpret_cast<const char*>(gl.GetString(GL_VERSION)),
	    reinterpret_cast<const char*>(gl.GetString(GL_RENDERER))
	);

	m_created = true;
	m_triangle_program = link(triangle_vs, triangle_fs);
	m_box_program = link(box_vs, box_fs);
	m_line_program = link(line_vs, line_fs);
	if (m_triangle_program == 0 || m_box_program == 0 || m_line_program == 0) {
		return false;
	}
	m_box_view_projection = gl.GetUniformLocation(m_box_program, "u_view_projection");
	m_line_view_projection = gl.GetUniformLocation(m_line_program, "u_view_projection");

	gl.GenVertexArrays(1, &m_empty_vao);

	//! [box_buffers]
	const auto vertices = cubeVertices();
	const auto indices = cubeIndices();
	gl.GenVertexArrays(1, &m_box_vao);
	gl.BindVertexArray(m_box_vao);

	gl.GenBuffers(1, &m_box_vertices);
	gl.BindBuffer(GL_ARRAY_BUFFER, m_box_vertices);
	gl.BufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices.data(), GL_STATIC_DRAW);
	gl.EnableVertexAttribArray(0);
	gl.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(MeshVertex), reinterpret_cast<void*>(offsetof(MeshVertex, position)));
	gl.EnableVertexAttribArray(1);
	gl.VertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(MeshVertex), reinterpret_cast<void*>(offsetof(MeshVertex, normal)));

	gl.GenBuffers(1, &m_box_indices);
	gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_box_indices);    // remembered by the VAO
	gl.BufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices.data(), GL_STATIC_DRAW);

	// the instance buffer starts empty and is refilled every frame
	gl.GenBuffers(1, &m_box_instances);
	gl.BindBuffer(GL_ARRAY_BUFFER, m_box_instances);
	for (GLuint column = 0; column < 4; ++column) {
		const GLuint slot = 2 + column;
		gl.EnableVertexAttribArray(slot);
		gl.VertexAttribPointer(
		    slot,
		    4,
		    GL_FLOAT,
		    GL_FALSE,
		    sizeof(BoxInstance),
		    reinterpret_cast<void*>(offsetof(BoxInstance, world) + (sizeof(glm::vec4) * column))
		);
		gl.VertexAttribDivisor(slot, 1);
	}
	gl.EnableVertexAttribArray(6);
	gl.VertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, sizeof(BoxInstance), reinterpret_cast<void*>(offsetof(BoxInstance, color)));
	gl.VertexAttribDivisor(6, 1);
	//! [box_buffers]

	gl.GenVertexArrays(1, &m_line_vao);
	gl.BindVertexArray(m_line_vao);
	gl.GenBuffers(1, &m_line_vertices);
	gl.BindBuffer(GL_ARRAY_BUFFER, m_line_vertices);
	gl.EnableVertexAttribArray(0);
	gl.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(LineVertex), reinterpret_cast<void*>(offsetof(LineVertex, position)));
	gl.EnableVertexAttribArray(1);
	gl.VertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(LineVertex), reinterpret_cast<void*>(offsetof(LineVertex, color)));

	gl.BindVertexArray(0);
	return true;
}

void Renderer::destroy() {
	// glDelete* ignores 0, so a half-finished create() cleans up the same way
	if (!m_created) {
		return;
	}
	m_created = false;
	gl.DeleteProgram(m_triangle_program);
	gl.DeleteProgram(m_box_program);
	gl.DeleteProgram(m_line_program);
	const GLuint buffers[] = {m_box_vertices, m_box_indices, m_box_instances, m_line_vertices};
	gl.DeleteBuffers(4, buffers);
	const GLuint arrays[] = {m_empty_vao, m_box_vao, m_line_vao};
	gl.DeleteVertexArrays(3, arrays);
	m_triangle_program = m_box_program = m_line_program = 0;
	m_box_vertices = m_box_indices = m_box_instances = m_line_vertices = 0;
	m_empty_vao = m_box_vao = m_line_vao = 0;
}

void Renderer::resize(u32 width, u32 height) {
	m_width = width > 0 ? width : 1;
	m_height = height > 0 ? height : 1;
}

auto Renderer::aspect() const -> f32 {
	return static_cast<f32>(m_width) / static_cast<f32>(m_height);
}

//! [begin_frame]
void Renderer::beginFrame(glm::vec4 color) {
	gl.Viewport(0, 0, static_cast<GLsizei>(m_width), static_cast<GLsizei>(m_height));
	gl.ClearColor(color.r, color.g, color.b, color.a);
	gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

//! [begin_frame]

//! [draw_triangle]
void Renderer::drawTriangle() {
	gl.Disable(GL_DEPTH_TEST);
	gl.UseProgram(m_triangle_program);
	gl.BindVertexArray(m_empty_vao);
	gl.DrawArrays(GL_TRIANGLES, 0, 3);
}

//! [draw_triangle]

//! [draw_boxes]
void Renderer::drawBoxes(const glm::mat4& view_projection, std::span<const BoxInstance> boxes) {
	if (boxes.empty()) {
		return;
	}
	gl.Enable(GL_DEPTH_TEST);
	gl.DepthFunc(GL_LESS);
	gl.Enable(GL_CULL_FACE);
	gl.UseProgram(m_box_program);
	gl.UniformMatrix4fv(m_box_view_projection, 1, GL_FALSE, glm::value_ptr(view_projection));
	gl.BindVertexArray(m_box_vao);
	gl.BindBuffer(GL_ARRAY_BUFFER, m_box_instances);
	// orphan and refill: the driver hands us fresh memory instead of waiting for last frame's draw
	gl.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(boxes.size_bytes()), boxes.data(), GL_STREAM_DRAW);
	gl.DrawElementsInstanced(GL_TRIANGLES, 36, GL_UNSIGNED_SHORT, nullptr, static_cast<GLsizei>(boxes.size()));
	gl.Disable(GL_CULL_FACE);
}

//! [draw_boxes]

void Renderer::drawLines(const glm::mat4& view_projection, std::span<const LineVertex> vertices, bool depth_test) {
	if (vertices.empty()) {
		return;
	}
	if (depth_test) {
		gl.Enable(GL_DEPTH_TEST);
	} else {
		gl.Disable(GL_DEPTH_TEST);
	}
	gl.UseProgram(m_line_program);
	gl.UniformMatrix4fv(m_line_view_projection, 1, GL_FALSE, glm::value_ptr(view_projection));
	gl.BindVertexArray(m_line_vao);
	gl.BindBuffer(GL_ARRAY_BUFFER, m_line_vertices);
	gl.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size_bytes()), vertices.data(), GL_STREAM_DRAW);
	gl.DrawArrays(GL_LINES, 0, static_cast<GLsizei>(vertices.size()));
}

}

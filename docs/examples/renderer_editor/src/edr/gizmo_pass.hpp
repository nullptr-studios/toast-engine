/**
 * @file gizmo_pass.hpp
 * @brief GizmoPass: draws the editor's transform gizmo from an editor::GizmoDrawList.
 *
 * This is mafia-voxels' GizmoPass (`src/renderer/passes/debug/gizmo_pass.cpp`
 * and `assets/shaders/gizmo.slang`) ported to OpenGL 3.3, minus the labels.
 * Lines become screen-space quads so their width is in pixels, triangles are
 * flat shaded from the view direction, and everything is drawn twice against
 * the scene's depth: stippled and faded where the scene hides it, solid where
 * it's in front.
 *
 * Only compiled with the editor SDK (EDR_HAS_EDITOR), since the draw list is
 * an editor type.
 */

#pragma once

#if EDR_HAS_EDITOR

#include "edr/gl.hpp"

#include <editor/gizmo_draw_list.hpp>
#include <glm/glm.hpp>
#include <toast/types.hpp>
#include <utility>
#include <vector>

namespace edr {

class GizmoPass {
public:
	GizmoPass() = default;
	~GizmoPass();

	GizmoPass(const GizmoPass&) = delete;
	auto operator=(const GizmoPass&) -> GizmoPass& = delete;

	/**
	 * @brief Compiles the two programs and makes the buffers. The context must be current.
	 * @return False if a shader didn't compile; the editor then keeps drawing its debug-line fallback.
	 */
	auto create() -> bool;

	/// Deletes every GL object. The context must still be current.
	void destroy();

	/// What draw() needs to know about the camera.
	struct Camera {
		glm::mat4 view_projection {1.0F};
		glm::vec3 eye {0.0F};         ///< Camera position, world space.
		glm::vec3 forward {0.0F};     ///< Unit view direction.
		bool orthographic = false;
		glm::vec2 viewport {1.0F};    ///< Output size in pixels.
	};

	/**
	 * @brief Draws the gizmo into the bound framebuffer, over a scene whose depth is still in the depth buffer.
	 * @param camera  The frame's camera.
	 * @param list    The gizmo, as the editor last sent it.
	 */
	void draw(const Camera& camera, const editor::GizmoDrawList& list);

private:
	/// One corner of a line's quad; every corner carries both ends and the shader pushes it sideways.
	struct LineVertex {
		glm::vec3 a {0.0F};
		glm::vec3 b {0.0F};
		glm::vec4 color {1.0F};
		glm::vec4 params {0.0F};    ///< x end (0 start, 1 end), y side (-1 or 1), z width in pixels, w 1 when dotted.
	};

	/// One corner of a flat shaded triangle.
	struct TriangleVertex {
		glm::vec3 position {0.0F};
		glm::vec3 normal {0.0F};
		glm::vec4 color {1.0F};
	};

	bool m_created = false;
	GLuint m_line_program = 0;
	GLuint m_triangle_program = 0;
	GLuint m_line_vao = 0;
	GLuint m_line_buffer = 0;
	GLuint m_triangle_vao = 0;
	GLuint m_triangle_buffer = 0;

	// uniform locations, per program
	GLint m_line_view_projection = -1;
	GLint m_line_viewport = -1;
	GLint m_line_occluded = -1;
	GLint m_triangle_view_projection = -1;
	GLint m_triangle_eye = -1;
	GLint m_triangle_forward = -1;
	GLint m_triangle_occluded = -1;

	// rebuilt every frame; kept so a steady gizmo doesn't allocate
	std::vector<LineVertex> m_lines;
	std::vector<TriangleVertex> m_triangles;
	std::vector<std::pair<f32, usize>> m_order;
};

}

#endif

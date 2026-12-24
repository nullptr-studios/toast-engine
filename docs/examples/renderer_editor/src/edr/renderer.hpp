/**
 * @file renderer.hpp
 * @brief Renderer, the OpenGL part: shaders, buffers and the three things it can draw.
 *
 * It knows nothing about nodes or the engine. It gets plain data (matrices,
 * instances, line vertices) and turns it into GL calls, which is what makes
 * it easy to swap for the Vulkan, DirectX 12 or software versions.
 */

#pragma once

#include "edr/debug_draw.hpp"
#include "edr/gl.hpp"
#include "edr/scene.hpp"

#include <glm/glm.hpp>
#include <span>
#include <toast/types.hpp>
#include <vector>

namespace edr {

//! [view_modes]
/// What the box shader outputs; the editor's View mode menu picks one.
enum class ViewMode : u32 {
	lit = 0,          ///< The normal picture.
	unlit = 1,        ///< Cube colors with no lighting.
	normals = 2,      ///< World-space normals as colors.
	depth = 3,        ///< Distance from the camera, white near to black at 100 m.
	wireframe = 4,    ///< Triangle edges only.
};
//! [view_modes]

class Renderer {
public:
	Renderer() = default;
	~Renderer();

	Renderer(const Renderer&) = delete;
	auto operator=(const Renderer&) -> Renderer& = delete;

	/**
	 * @brief Compiles the shaders and creates the buffers. The context must be current.
	 * @return False if a shader didn't compile or link (the log has the driver's message).
	 */
	auto create() -> bool;

	/// Deletes every GL object. The context must still be current.
	void destroy();

	/**
	 * @brief Sets the size of the area drawn to.
	 * @param width   Width in pixels.
	 * @param height  Height in pixels.
	 */
	void resize(u32 width, u32 height);

	/// Width over height, 1 before the first resize.
	[[nodiscard]]
	auto aspect() const -> f32;

	/**
	 * @brief Clears color and depth.
	 * @param color  Clear color.
	 */
	void beginFrame(glm::vec4 color);

	/// Draws one colored triangle in the middle of the screen; the "it works" test.
	void drawTriangle();

	/**
	 * @brief Draws every box in one instanced draw call.
	 * @param view_projection  Projection times view.
	 * @param boxes            One instance per box.
	 */
	void drawBoxes(const glm::mat4& view_projection, std::span<const BoxInstance> boxes);

	/**
	 * @brief Draws line segments (every two vertices make one).
	 * @param view_projection  Projection times view.
	 * @param vertices         Segment ends.
	 * @param depth_test       False to draw them over everything.
	 */
	void drawLines(const glm::mat4& view_projection, std::span<const LineVertex> vertices, bool depth_test);

	/// Sets what drawBoxes() shows. `near_plane` and `far_plane` are only used by ViewMode::depth.
	void setViewMode(ViewMode mode, f32 near_plane, f32 far_plane);

	/**
	 * @brief Draws into an offscreen framebuffer of this size instead of the window.
	 *
	 * Recreates the framebuffer when the size changes; also sets the viewport size
	 * like resize(). Pass 0 x 0 to go back to the window.
	 *
	 * @param width   Width in pixels.
	 * @param height  Height in pixels.
	 * @return False if the driver rejected the framebuffer.
	 */
	auto setOffscreen(u32 width, u32 height) -> bool;

	/**
	 * @brief Copies the offscreen color buffer to `dst` as BGRA bytes, bottom row first.
	 *
	 * Blocks until the GPU has finished the frame.
	 *
	 * @param dst  Resized to `width * height * 4`.
	 */
	void readPixels(std::vector<u8>& dst);

private:
	bool m_created = false;    ///< Set once create() starts making GL objects; destroy() is a no-op otherwise.
	u32 m_width = 1;
	u32 m_height = 1;

	GLuint m_triangle_program = 0;
	GLuint m_box_program = 0;
	GLuint m_line_program = 0;
	GLint m_box_view_projection = -1;
	GLint m_line_view_projection = -1;
	GLint m_box_mode = -1;
	GLint m_box_planes = -1;
	ViewMode m_mode = ViewMode::lit;

	GLuint m_framebuffer = 0;    ///< 0 while drawing to the window.
	GLuint m_color_buffer = 0;
	GLuint m_depth_buffer = 0;

	GLuint m_empty_vao = 0;    ///< Core profile needs a VAO bound even when the shader makes its own vertices.
	GLuint m_box_vao = 0;
	GLuint m_box_vertices = 0;
	GLuint m_box_indices = 0;
	GLuint m_box_instances = 0;
	GLuint m_line_vao = 0;
	GLuint m_line_vertices = 0;
};

}

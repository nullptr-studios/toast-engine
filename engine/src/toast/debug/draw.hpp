/**
 * @file draw.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief Immediate-mode debug shapes (lines, boxes, spheres, text...) drawn by whichever extension provides the service
 *
 * The engine only defines the interface. A renderer extension provides
 * IDebugDraw through the services registry and draws what it's given. With
 * no provider every call here is a cheap no-op, so gameplay code can draw
 * freely without checking.
 *
 * @code
 * using namespace toast;
 * debug::line(start, hit.point, debug::red);
 * debug::sphere(hit.point, 0.1F, debug::yellow, {.fill = true});
 * debug::text(hit.point + glm::vec3(0, 0.3F, 0), "hit", debug::white, {.duration = 2.0F});
 * @endcode
 *
 * Nodes can also register a drawer that runs every frame while debug drawing
 * is on (see addDrawer()).
 *
 * @ingroup api_debugdraw
 * @threadsafe
 * @see @ref manual_debug_draw, @ref manual_services
 */

#pragma once

#include <cmath>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <string_view>
#include <toast/export.hpp>
#include <toast/services.hpp>
#include <toast/types.hpp>
#include <toast/uid.hpp>

namespace toast {
class Node3D;
class INodeOwner;
}

/// Debug drawing front end
namespace toast::debug {

inline constexpr glm::vec4 white {1.0F, 1.0F, 1.0F, 1.0F};     ///< Default color
inline constexpr glm::vec4 red {1.0F, 0.2F, 0.2F, 1.0F};       ///< Soft red
inline constexpr glm::vec4 green {0.2F, 1.0F, 0.2F, 1.0F};     ///< Soft green
inline constexpr glm::vec4 blue {0.2F, 0.4F, 1.0F, 1.0F};      ///< Soft blue
inline constexpr glm::vec4 yellow {1.0F, 1.0F, 0.2F, 1.0F};    ///< Yellow; the default for frustums

/// How a shape is drawn, use designated initializers: `{.fill = true}`
struct Style {
	bool fill = false;         ///< Solid instead of wireframe, where the shape supports it
	bool depth_test = true;    ///< False to draw on top of everything
	f32 duration = 0.0F;       ///< Seconds to keep the shape; 0 means this frame only
	u16 segments = 0;          ///< Subdivisions for round shapes (sphere, cone, capsule); 0 lets the renderer pick
};

/**
 * @brief The service a renderer implements, gameplay code calls the free functions below instead
 *
 * Calls can come from any thread, so implementations must be thread safe.
 */
struct IDebugDraw {
	static constexpr std::string_view service_name = "toast.debug_draw";    ///< Registry name

	virtual ~IDebugDraw() = default;

	/**
	 * @brief Draws a line segment
	 * @param a      Start, world space
	 * @param b      End
	 * @param color  RGBA
	 * @param style  Style
	 */
	virtual void line(glm::vec3 a, glm::vec3 b, glm::vec4 color, const Style& style) = 0;
	/**
	 * @brief Draws an arrow
	 * @param from       Tail
	 * @param to         Tip
	 * @param color      RGBA
	 * @param head_size  Head length in world units
	 * @param style      Style
	 */
	virtual void arrow(glm::vec3 from, glm::vec3 to, glm::vec4 color, f32 head_size, const Style& style) = 0;
	/**
	 * @brief Draws a unit cube (-0.5 to 0.5) transformed by @p transform
	 * @param transform  Placement, rotation and size
	 * @param color      RGBA
	 * @param style      Style
	 */
	virtual void box(const glm::mat4& transform, glm::vec4 color, const Style& style) = 0;
	/**
	 * @brief Draws a sphere
	 * @param center  Center
	 * @param radius  Radius
	 * @param color   RGBA
	 * @param style   Style
	 */
	virtual void sphere(glm::vec3 center, f32 radius, glm::vec4 color, const Style& style) = 0;
	/**
	 * @brief Draws a capsule along the transform's Y axis
	 * @param transform  Placement and rotation
	 * @param radius     Radius
	 * @param height     Height of the cylinder part
	 * @param color      RGBA
	 * @param style      Style
	 */
	virtual void capsule(const glm::mat4& transform, f32 radius, f32 height, glm::vec4 color, const Style& style) = 0;
	/**
	 * @brief Draws a cone, such as a spotlight's
	 * @param apex                Tip
	 * @param direction           Axis direction (normalized)
	 * @param length              Distance from apex to base
	 * @param half_angle_degrees  Half the opening angle
	 * @param color               RGBA
	 * @param style               Style
	 */
	virtual void
	    cone(glm::vec3 apex, glm::vec3 direction, f32 length, f32 half_angle_degrees, glm::vec4 color, const Style& style) = 0;
	/**
	 * @brief Draws the frustum a camera matrix sees
	 * @param view_projection  The camera's projection times view
	 * @param color            RGBA
	 * @param style            Style
	 */
	virtual void frustum(const glm::mat4& view_projection, glm::vec4 color, const Style& style) = 0;
	/**
	 * @brief Draws red, green and blue lines for a transform's X, Y and Z axes
	 * @param transform  The transform
	 * @param size       Axis length
	 * @param style      Style
	 */
	virtual void axes(const glm::mat4& transform, f32 size, const Style& style) = 0;
	/**
	 * @brief Draws screen-facing text at a world position
	 * @param position  Anchor
	 * @param text      Text; copy it, the view dies after the call
	 * @param color     RGBA
	 * @param style     Style
	 */
	virtual void text(glm::vec3 position, std::string_view text, glm::vec4 color, const Style& style) = 0;
	/**
	 * @brief Draws a camera-facing textured quad, such as an editor icon
	 * @param position  Center
	 * @param size      Size in world units
	 * @param texture   Texture asset
	 * @param tint      Multiplied with the texture
	 * @param style     Style
	 */
	virtual void billboard(glm::vec3 position, f32 size, UID texture, glm::vec4 tint, const Style& style) = 0;
	/**
	 * @brief Draws a mesh asset, such as a ghost preview
	 * @param mesh       Mesh asset
	 * @param transform  Placement
	 * @param tint       Color
	 * @param style      Style
	 */
	virtual void mesh(UID mesh, const glm::mat4& transform, glm::vec4 tint, const Style& style) = 0;
};

/**
 * @brief Returns whether anything provides debug drawing right now
 *
 * Check it before computing something expensive just to draw it.
 *
 * @return True with a provider
 */
[[nodiscard]]
inline auto enabled() noexcept -> bool {
	return services::get<IDebugDraw>() != nullptr;
}

/**
 * @brief Draws a line, see IDebugDraw::line()
 * @param a      Start
 * @param b      End
 * @param color  RGBA
 * @param style  Style
 */
inline void line(glm::vec3 a, glm::vec3 b, glm::vec4 color = white, const Style& style = {}) {
	if (auto* d = services::get<IDebugDraw>()) {
		d->line(a, b, color, style);
	}
}

/**
 * @brief Draws an arrow, see IDebugDraw::arrow()
 * @param from       Tail
 * @param to         Tip
 * @param color      RGBA
 * @param head_size  Head length
 * @param style      Style
 */
inline void arrow(glm::vec3 from, glm::vec3 to, glm::vec4 color = white, f32 head_size = 0.2F, const Style& style = {}) {
	if (auto* d = services::get<IDebugDraw>()) {
		d->arrow(from, to, color, head_size, style);
	}
}

/**
 * @brief Draws a transformed unit cube, see IDebugDraw::box()
 * @param transform  Placement, rotation and size
 * @param color      RGBA
 * @param style      Style
 */
inline void box(const glm::mat4& transform, glm::vec4 color = white, const Style& style = {}) {
	if (auto* d = services::get<IDebugDraw>()) {
		d->box(transform, color, style);
	}
}

/**
 * @brief Draws an axis-aligned box between two corners
 * @param min    Lowest corner
 * @param max    Highest corner
 * @param color  RGBA
 * @param style  Style
 */
inline void box(glm::vec3 min, glm::vec3 max, glm::vec4 color = white, const Style& style = {}) {
	if (auto* d = services::get<IDebugDraw>()) {
		glm::mat4 t(1.0F);
		t[3] = glm::vec4((min + max) * 0.5F, 1.0F);
		t[0][0] = max.x - min.x;
		t[1][1] = max.y - min.y;
		t[2][2] = max.z - min.z;
		d->box(t, color, style);
	}
}

/**
 * @brief Draws a sphere
 * @param center  Center
 * @param radius  Radius
 * @param color   RGBA
 * @param style   Style
 */
inline void sphere(glm::vec3 center, f32 radius, glm::vec4 color = white, const Style& style = {}) {
	if (auto* d = services::get<IDebugDraw>()) {
		d->sphere(center, radius, color, style);
	}
}

/**
 * @brief Draws a capsule along the transform's Y axis
 * @param transform  Placement and rotation
 * @param radius     Radius
 * @param height     Cylinder height
 * @param color      RGBA
 * @param style      Style
 */
inline void capsule(const glm::mat4& transform, f32 radius, f32 height, glm::vec4 color = white, const Style& style = {}) {
	if (auto* d = services::get<IDebugDraw>()) {
		d->capsule(transform, radius, height, color, style);
	}
}

/**
 * @brief Draws a cone
 * @param apex                Tip
 * @param direction           Axis direction
 * @param length              Apex to base
 * @param half_angle_degrees  Half the opening angle
 * @param color               RGBA
 * @param style               Style
 */
inline void cone(
    glm::vec3 apex, glm::vec3 direction, f32 length, f32 half_angle_degrees, glm::vec4 color = white, const Style& style = {}
) {
	if (auto* d = services::get<IDebugDraw>()) {
		d->cone(apex, direction, length, half_angle_degrees, color, style);
	}
}

/**
 * @brief Draws a camera frustum
 * @param view_projection  Projection times view
 * @param color            RGBA, yellow by default
 * @param style            Style
 */
inline void frustum(const glm::mat4& view_projection, glm::vec4 color = yellow, const Style& style = {}) {
	if (auto* d = services::get<IDebugDraw>()) {
		d->frustum(view_projection, color, style);
	}
}

/**
 * @brief Builds a transform from a position, a rotation and a scale, for box(), capsule() and mesh()
 * @param position  Translation
 * @param rotation  Orientation
 * @param scale     Size along each local axis; 1 keeps the shape's own size
 * @return `translate * rotate * scale`
 */
inline auto placement(glm::vec3 position, glm::quat rotation, glm::vec3 scale = glm::vec3(1.0F)) -> glm::mat4 {
	glm::mat4 t = glm::mat4_cast(rotation);
	t[0] *= scale.x;
	t[1] *= scale.y;
	t[2] *= scale.z;
	t[3] = glm::vec4(position, 1.0F);
	return t;
}

/**
 * @brief Draws what a perspective camera sees, from its placement and lens, as twelve lines
 *
 * It works out the eight corners itself instead of going through a projection matrix, so it doesn't
 * depend on the renderer's depth range or handedness. The camera looks along its local +Y and +Z is
 * up, like every Node3D (Node3D::world_forward, Node3D::world_up).
 *
 * @code
 * debug::frustum(camera->world_position, camera->world_rotation, 70.0f, 16.0f / 9.0f, 0.1f, 50.0f);
 * @endcode
 *
 * @param position     Camera position
 * @param rotation     Camera rotation
 * @param fov_degrees  Vertical field of view
 * @param aspect       Width over height
 * @param near_plane   Distance to the near plane
 * @param far_plane    Distance to the far plane
 * @param color        RGBA, yellow by default
 * @param style        Style
 */
inline void frustum(
    glm::vec3 position, glm::quat rotation, f32 fov_degrees, f32 aspect, f32 near_plane, f32 far_plane, glm::vec4 color = yellow,
    const Style& style = {}
) {
	auto* d = services::get<IDebugDraw>();
	if (d == nullptr) {
		return;
	}
	const glm::vec3 forward = rotation * glm::vec3(0.0F, 1.0F, 0.0F);
	const glm::vec3 up = rotation * glm::vec3(0.0F, 0.0F, 1.0F);
	const glm::vec3 right = glm::cross(forward, up);
	const f32 tan_half = std::tan(glm::radians(fov_degrees) * 0.5F);

	// corners of one plane: counterclockwise from bottom left, seen from the camera
	auto plane = [&](f32 distance, glm::vec3(&out)[4]) {
		const glm::vec3 center = position + forward * distance;
		const f32 half_h = distance * tan_half;
		const f32 half_w = half_h * aspect;
		out[0] = center - right * half_w - up * half_h;
		out[1] = center + right * half_w - up * half_h;
		out[2] = center + right * half_w + up * half_h;
		out[3] = center - right * half_w + up * half_h;
	};
	glm::vec3 near_corners[4];
	glm::vec3 far_corners[4];
	plane(near_plane, near_corners);
	plane(far_plane, far_corners);
	for (int i = 0; i < 4; ++i) {
		d->line(near_corners[i], near_corners[(i + 1) % 4], color, style);
		d->line(far_corners[i], far_corners[(i + 1) % 4], color, style);
		d->line(near_corners[i], far_corners[i], color, style);
	}
}

/**
 * @brief Draws a transform's axes in red, green and blue
 * @param transform  The transform
 * @param size       Axis length
 * @param style      Style
 */
inline void axes(const glm::mat4& transform, f32 size = 1.0F, const Style& style = {}) {
	if (auto* d = services::get<IDebugDraw>()) {
		d->axes(transform, size, style);
	}
}

/**
 * @brief Draws text at a world position
 * @param position  Anchor
 * @param str       Text
 * @param color     RGBA
 * @param style     Style
 */
inline void text(glm::vec3 position, std::string_view str, glm::vec4 color = white, const Style& style = {}) {
	if (auto* d = services::get<IDebugDraw>()) {
		d->text(position, str, color, style);
	}
}

/**
 * @brief Draws a camera-facing textured quad
 * @param position  Center
 * @param size      World size
 * @param texture   Texture asset
 * @param tint      Color
 * @param style     Style
 */
inline void billboard(glm::vec3 position, f32 size, UID texture, glm::vec4 tint = white, const Style& style = {}) {
	if (auto* d = services::get<IDebugDraw>()) {
		d->billboard(position, size, texture, tint, style);
	}
}

/**
 * @brief Draws a mesh asset
 * @param mesh_asset  Mesh asset
 * @param transform   Placement
 * @param tint        Color
 * @param style       Style
 */
inline void mesh(UID mesh_asset, const glm::mat4& transform, glm::vec4 tint = white, const Style& style = {}) {
	if (auto* d = services::get<IDebugDraw>()) {
		d->mesh(mesh_asset, transform, tint, style);
	}
}

/// Per-node draw callback, a plain function pointer; capture-less lambdas convert to it
using Drawer = void (*)(Node3D& node);

/**
 * @brief Registers @p drawer to run for @p node whenever debug drawers run, replaces an earlier one for the same node
 *
 * Call removeDrawer() before the node dies. Drawers registered by an extension
 * are dropped when it unloads.
 *
 * @code
 * Volume::Volume() {
 *     debug::addDrawer(this, [](Node3D& node) { static_cast<Volume&>(node).drawDebug(); });
 * }
 * @endcode
 *
 * @param node    The node
 * @param drawer  The callback
 */
TOAST_API void addDrawer(Node3D* node, Drawer drawer);
/**
 * @brief Removes @p node's drawer, if any
 * @param node  The node
 */
TOAST_API void removeDrawer(Node3D* node);

/**
 * @brief Runs the registered drawers, called by the debug-draw provider, usually once a frame
 *
 * Does nothing without a provider. The list is copied first, so drawers may
 * add or remove drawers while running.
 *
 * @param owner      Only run drawers for nodes in this world; null runs all
 * @param secondary  A second world to include, such as the editor world next to the play world
 */
TOAST_API void runDrawers(const INodeOwner* owner = nullptr, const INodeOwner* secondary = nullptr);

}

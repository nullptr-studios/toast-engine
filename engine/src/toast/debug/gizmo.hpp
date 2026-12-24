/**
 * @file gizmo.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @api TOAST_API
 * @brief Immediate-mode interactive gizmos: move, rotate and scale handles, custom handle shapes, icons and outlines
 *
 * Like debug drawing, the engine only defines the interface; an extension (the
 * editor's viewport, or an in-game tool) provides IGizmos. Call a gizmo
 * every frame you want it shown, with an id that stays the same between
 * frames, and apply the Result.
 *
 * @code
 * using namespace toast;
 * if (auto r = gizmo::translate(node.uid().data(), node.getWorldTransform(), 0.25F)) {
 *     node.world_position += r.delta;    // delta is in world units
 * }
 * @endcode
 *
 * Without a provider every call returns an empty Result.
 *
 * @ingroup api_debugdraw
 * @see @ref manual_debug_draw, @ref manual_services
 */

#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <string_view>
#include <toast/services.hpp>
#include <toast/types.hpp>
#include <toast/uid.hpp>
#include <utility>
#include <vector>

/// Gizmo front end
namespace toast::gizmo {

/// How dragging a handle maps pointer motion to a change
enum class Constraint : u8 {
	none,      ///< Not draggable; hover and click only
	axis,      ///< Along Handle::axis
	plane,     ///< In the plane whose normal is Handle::axis
	free,      ///< In the camera's view plane
	ring,      ///< Rotation around Handle::axis
	screen,    ///< By screen distance, such as uniform scale
};

/// One piece of a handle's geometry, in the shape's local space, build them with the static helpers
struct Primitive {
	/// Shape of the piece
	enum class Kind : u8 {
		line,                    ///< Line from a to b
		arrow,                   ///< Arrow from a to b with head size `size`
		box,                     ///< Box at a with half extents b
		sphere,                  ///< Sphere at a with radius `size`
		ring,                    ///< Circle at a, normal b, radius `size`
		cone,                    ///< Cone (no helper yet)
		quad,                    ///< Flat rectangle at a with half extents b
		mesh,                    ///< Mesh asset `mesh` placed by `local`
	};

	Kind kind = Kind::line;    ///< Which shape
	glm::vec3 a {0.0F};        ///< First point or center
	glm::vec3 b {0.0F};        ///< Second point, extents or normal
	f32 size = 0.0F;           ///< Radius or head size
	UID mesh;                  ///< Mesh asset, for Kind::mesh
	glm::mat4 local {1.0F};    ///< Mesh placement, for Kind::mesh

	                           /**
														  * @brief A line
														  * @param from  Start
														  * @param to    End
														  * @return The primitive
														  */
	static auto line(glm::vec3 from, glm::vec3 to) -> Primitive { return {.kind = Kind::line, .a = from, .b = to}; }

	/**
	 * @brief An arrow
	 * @param from  Tail
	 * @param to    Tip
	 * @param head  Head size
	 * @return The primitive
	 */
	static auto arrow(glm::vec3 from, glm::vec3 to, f32 head = 0.15F) -> Primitive {
		return {.kind = Kind::arrow, .a = from, .b = to, .size = head};
	}

	/**
	 * @brief A box
	 * @param center   Center
	 * @param extents  Half size per axis
	 * @return The primitive
	 */
	static auto box(glm::vec3 center, glm::vec3 extents) -> Primitive { return {.kind = Kind::box, .a = center, .b = extents}; }

	/**
	 * @brief A sphere
	 * @param center  Center
	 * @param radius  Radius
	 * @return The primitive
	 */
	static auto sphere(glm::vec3 center, f32 radius) -> Primitive { return {.kind = Kind::sphere, .a = center, .size = radius}; }

	/**
	 * @brief A circle
	 * @param center  Center
	 * @param normal  Plane normal
	 * @param radius  Radius
	 * @return The primitive
	 */
	static auto ring(glm::vec3 center, glm::vec3 normal, f32 radius) -> Primitive {
		return {.kind = Kind::ring, .a = center, .b = normal, .size = radius};
	}

	/**
	 * @brief A flat rectangle; one extent should be 0
	 * @param center   Center
	 * @param extents  Half size per axis
	 * @return The primitive
	 */
	static auto quad(glm::vec3 center, glm::vec3 extents) -> Primitive { return {.kind = Kind::quad, .a = center, .b = extents}; }

	/**
	 * @brief A mesh asset
	 * @param asset  Mesh UID
	 * @param local  Placement within the shape
	 * @return The primitive
	 */
	static auto meshAsset(UID asset, const glm::mat4& local) -> Primitive {
		return {.kind = Kind::mesh, .mesh = asset, .local = local};
	}
};

/// One draggable part of a gizmo: what it looks like and how it moves
struct Handle {
	std::vector<Primitive> geometry;                    ///< What to draw and hit-test
	Constraint constraint = Constraint::free;           ///< How a drag maps to change
	glm::vec3 axis {0.0F, 0.0F, 1.0F};                  ///< Axis or plane normal, in the shape's local space
	glm::vec4 color {1.0F};                             ///< Idle color
	glm::vec4 hover_color {1.0F, 1.0F, 0.4F, 1.0F};     ///< Color under the pointer
	glm::vec4 active_color {1.0F, 0.8F, 0.2F, 1.0F};    ///< Color while dragged
	f32 snap = 0.0F;                                    ///< Snap step (units, or degrees for rings); 0 for none
};

/// A whole gizmo: handles placed by a transform
struct Shape {
	glm::mat4 transform {1.0F};     ///< Where the gizmo sits
	std::vector<Handle> handles;    ///< Its handles; Result indices point into this
	f32 screen_size = 0.0F;         ///< If above 0, scale so one local unit is this many pixels regardless of distance
	bool always_on_top = true;      ///< Draw over scene geometry
};

/// What happened to a gizmo this frame, converts to true while something should be applied
struct Result {
	i32 hovered = -1;                               ///< Handle under the pointer, or -1
	i32 active = -1;                                ///< Handle being dragged, or -1
	bool started = false;                           ///< A drag began this frame
	bool dragging = false;                          ///< A drag is in progress
	bool released = false;                          ///< A drag ended this frame
	bool clicked = false;                           ///< Pressed and released without dragging
	glm::vec3 delta {0.0F};                         ///< Change since last frame (world units)
	glm::vec3 total {0.0F};                         ///< Change since the drag started
	glm::quat rotation {1.0F, 0.0F, 0.0F, 0.0F};    ///< For ring handles: rotation since last frame
	f32 angle = 0.0F;                               ///< For ring handles: total angle in degrees

	                                                /// True while dragging or on the release frame
	explicit operator bool() const noexcept { return dragging || released; }
};

/// Pointer state the host feeds in, in viewport pixels
struct Pointer {
	bool valid = false;           ///< False when the pointer is outside the viewport
	glm::vec2 position {0.0F};    ///< Position in pixels
	bool down = false;            ///< Primary button held
};

/**
 * @brief The gizmo service a viewport implements
 * @mainthread
 */
struct IGizmos {
	static constexpr std::string_view service_name = "toast.gizmos";    ///< Registry name

	virtual ~IGizmos() = default;

	/**
	 * @brief Shows and updates a gizmo for this frame
	 * @param id     Stable id, such as a node UID's value
	 * @param shape  The gizmo
	 * @return What the user did
	 */
	virtual auto custom(u64 id, const Shape& shape) -> Result = 0;

	/**
	 * @brief Shows a clickable icon, such as for a light or camera
	 * @param id        Stable id
	 * @param position  World position
	 * @param texture   Icon texture
	 * @param tint      Color
	 * @return True when clicked this frame
	 */
	virtual auto icon(u64 id, glm::vec3 position, UID texture, glm::vec4 tint) -> bool = 0;

	/**
	 * @brief Asks for a selection outline around a node this frame
	 * @param node   Node UID
	 * @param color  Outline color
	 */
	virtual void outline(UID node, glm::vec4 color) = 0;

	/**
	 * @brief Feeds this frame's pointer state, the host calls it before gameplay asks for gizmos
	 * @param pointer  Pointer state
	 */
	virtual void setPointer(const Pointer& pointer) = 0;

	/**
	 * @brief Whether a gizmo is hovered or dragged, so the host shouldn't treat the click as selection
	 * @return True while capturing
	 */
	[[nodiscard]]
	virtual auto capturing() const -> bool = 0;

	/**
	 * @brief Returns and clears the outlines requested this frame, for the renderer
	 * @return Node and color pairs
	 */
	[[nodiscard]]
	virtual auto takeOutlines() -> std::vector<std::pair<UID, glm::vec4>> = 0;

	/**
	 * @brief Whether gizmos are shown at all right now (for example, only in the editor viewport)
	 * @return True when on
	 */
	[[nodiscard]]
	virtual auto active() const -> bool = 0;
};

/**
 * @brief Whether a provider exists and is showing gizmos
 * @return True when gizmo calls will do something
 */
[[nodiscard]]
inline auto active() noexcept -> bool {
	auto* g = services::get<IGizmos>();
	return g != nullptr && g->active();
}

/**
 * @brief Shows a custom gizmo, see IGizmos::custom()
 * @param id     Stable id
 * @param shape  The gizmo
 * @return What the user did; empty without a provider
 */
inline auto custom(u64 id, const Shape& shape) -> Result {
	if (auto* g = services::get<IGizmos>()) {
		return g->custom(id, shape);
	}
	return {};
}

/**
 * @brief Shows a clickable icon, see IGizmos::icon()
 * @param id        Stable id
 * @param position  World position
 * @param texture   Icon texture
 * @param tint      Color
 * @return True when clicked
 */
inline auto icon(u64 id, glm::vec3 position, UID texture, glm::vec4 tint = glm::vec4(1.0F)) -> bool {
	auto* g = services::get<IGizmos>();
	return g != nullptr && g->icon(id, position, texture, tint);
}

/**
 * @brief Outlines a node this frame, orange by default
 * @param node   Node UID
 * @param color  Outline color
 */
inline void outline(UID node, glm::vec4 color = {1.0F, 0.6F, 0.1F, 1.0F}) {
	if (auto* g = services::get<IGizmos>()) {
		g->outline(node, color);
	}
}

/**
 * @brief Builds the standard move gizmo: three axis arrows (handles 0-2) and three plane quads (3-5), 110 px tall
 * @param transform  Where to put it
 * @param snap       Snap step in units
 * @return The shape
 */
[[nodiscard]]
inline auto translateShape(const glm::mat4& transform, f32 snap = 0.0F) -> Shape {
	constexpr glm::vec4 axis_colors[] = {
	  {0.9F, 0.25F, 0.25F, 1.0F},
    {0.3F, 0.85F,  0.3F, 1.0F},
    {0.3F, 0.45F, 0.95F, 1.0F}
	};
	Shape shape {.transform = transform, .screen_size = 110.0F};
	for (i32 i = 0; i < 3; ++i) {
		glm::vec3 axis(0.0F);
		axis[i] = 1.0F;
		shape.handles.push_back({
		  .geometry = {Primitive::arrow({0.0F, 0.0F, 0.0F}, axis)},
		  .constraint = Constraint::axis,
		  .axis = axis,
		  .color = axis_colors[i],
		  .snap = snap,
		});
	}
	for (i32 i = 0; i < 3; ++i) {
		glm::vec3 normal(0.0F);
		normal[i] = 1.0F;
		const glm::vec3 center = (glm::vec3(1.0F) - normal) * 0.25F;
		shape.handles.push_back({
		  .geometry = {Primitive::quad(center, (glm::vec3(1.0F) - normal) * 0.08F)},
		  .constraint = Constraint::plane,
		  .axis = normal,
		  .color = axis_colors[i] * glm::vec4(1.0F, 1.0F, 1.0F, 0.5F),
		  .snap = snap,
		});
	}
	return shape;
}

/**
 * @brief Builds the standard rotate gizmo: one ring per axis (handles 0-2)
 * @param transform     Where to put it
 * @param snap_degrees  Snap step in degrees
 * @return The shape
 */
[[nodiscard]]
inline auto rotateShape(const glm::mat4& transform, f32 snap_degrees = 0.0F) -> Shape {
	constexpr glm::vec4 axis_colors[] = {
	  {0.9F, 0.25F, 0.25F, 1.0F},
    {0.3F, 0.85F,  0.3F, 1.0F},
    {0.3F, 0.45F, 0.95F, 1.0F}
	};
	Shape shape {.transform = transform, .screen_size = 110.0F};
	for (i32 i = 0; i < 3; ++i) {
		glm::vec3 axis(0.0F);
		axis[i] = 1.0F;
		shape.handles.push_back({
		  .geometry = {Primitive::ring({0.0F, 0.0F, 0.0F}, axis, 1.0F)},
		  .constraint = Constraint::ring,
		  .axis = axis,
		  .color = axis_colors[i],
		  .snap = snap_degrees,
		});
	}
	return shape;
}

/**
 * @brief Builds the standard scale gizmo: three axis handles ending in boxes (0-2) and a center box for uniform scale (3)
 * @param transform  Where to put it
 * @param snap       Snap step
 * @return The shape
 */
[[nodiscard]]
inline auto scaleShape(const glm::mat4& transform, f32 snap = 0.0F) -> Shape {
	constexpr glm::vec4 axis_colors[] = {
	  {0.9F, 0.25F, 0.25F, 1.0F},
    {0.3F, 0.85F,  0.3F, 1.0F},
    {0.3F, 0.45F, 0.95F, 1.0F}
	};
	Shape shape {.transform = transform, .screen_size = 110.0F};
	for (i32 i = 0; i < 3; ++i) {
		glm::vec3 axis(0.0F);
		axis[i] = 1.0F;
		shape.handles.push_back({
		  .geometry = {Primitive::line({0.0F, 0.0F, 0.0F}, axis), Primitive::box(axis, glm::vec3(0.06F))},
		  .constraint = Constraint::axis,
		  .axis = axis,
		  .color = axis_colors[i],
		  .snap = snap,
		});
	}
	shape.handles.push_back({
	  .geometry = {Primitive::box({0.0F, 0.0F, 0.0F}, glm::vec3(0.08F))},
	  .constraint = Constraint::screen,
	  .color = {0.9F, 0.9F, 0.9F, 1.0F},
	  .snap = snap,
	});
	return shape;
}

/**
 * @brief Shows a move gizmo
 * @param id         Stable id
 * @param transform  Where to put it
 * @param snap       Snap step
 * @return What the user did; apply Result::delta
 */
inline auto translate(u64 id, const glm::mat4& transform, f32 snap = 0.0F) -> Result {
	return custom(id, translateShape(transform, snap));
}

/**
 * @brief Shows a rotate gizmo
 * @param id            Stable id
 * @param transform     Where to put it
 * @param snap_degrees  Snap step in degrees
 * @return What the user did; apply Result::rotation
 */
inline auto rotate(u64 id, const glm::mat4& transform, f32 snap_degrees = 0.0F) -> Result {
	return custom(id, rotateShape(transform, snap_degrees));
}

/**
 * @brief Shows a scale gizmo
 * @param id         Stable id
 * @param transform  Where to put it
 * @param snap       Snap step
 * @return What the user did
 */
inline auto scale(u64 id, const glm::mat4& transform, f32 snap = 0.0F) -> Result {
	return custom(id, scaleShape(transform, snap));
}

}

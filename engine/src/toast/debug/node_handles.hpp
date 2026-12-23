/**
 * @file node_handles.hpp
 * @author Xein
 * @date 9 Dec 2026
 * @brief Per-node-type editing handles, such as the face handles that resize a box collider or a light's range
 *
 * A node type registers an INodeHandles implementation; the editor's
 * gizmo code asks it where the handles are, shows them, and forwards drags.
 *
 * @code
 * class BoxShapeHandles final : public toast::gizmo::INodeHandles { ... };
 * // in the extension's load hook:
 * toast::gizmo::registerNodeHandles<BoxShape>(std::make_unique<BoxShapeHandles>());
 * @endcode
 *
 * @ingroup api_debugdraw
 * @mainthread
 * @see @ref manual_debug_draw
 */

#pragma once

#include <array>
#include <functional>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <memory>
#include <optional>
#include <toast/export.hpp>
#include <toast/types.hpp>

namespace toast {
class Node;
}

namespace toast::gizmo {

// Ids 7-12 are the six face handles in -X, +X, -Y, +Y, -Z, +Z order, so
// sizeAxis() and sizeSign() can decode an id with plain arithmetic.
constexpr i8 size_neg_x = 7;     ///< Handle on the -X face
constexpr i8 size_pos_x = 8;     ///< Handle on the +X face
constexpr i8 size_neg_y = 9;     ///< Handle on the -Y face
constexpr i8 size_pos_y = 10;    ///< Handle on the +Y face
constexpr i8 size_neg_z = 11;    ///< Handle on the -Z face
constexpr i8 size_pos_z = 12;    ///< Handle on the +Z face

/**
 * @brief Axis of a size handle
 * @param handle  size_neg_x to size_pos_z
 * @return 0 for X, 1 for Y, 2 for Z
 */
constexpr auto sizeAxis(i8 handle) noexcept -> int {
	return (handle - size_neg_x) / 2;
}

/**
 * @brief Direction of a size handle along its axis
 * @param handle  size_neg_x to size_pos_z
 * @return -1 for the negative faces, +1 for the positive ones
 */
constexpr auto sizeSign(i8 handle) noexcept -> f32 {
	return (handle - size_neg_x) % 2 == 0 ? -1.0F : 1.0F;
}

/// Most handles one node can show
constexpr usize k_max_size_handles = 6;

/// Where one handle sits
struct SizeHandle {
	i8 handle = -1;            ///< Handle id; -1 for an unused slot
	glm::vec3 local {0.0F};    ///< Position in the node's local space
};

/// How a handle's drag is measured
enum class DragKind : u8 {
	axis,    ///< Distance along the handle's axis
	angle    ///< Angle, such as a spotlight's cone
};

/// One drag update passed to INodeHandles::drag()
struct SizeDrag {
	f32 delta = 0.0F;                                     ///< Total movement since the drag started (units or degrees)
	f32 snap = 0.0F;                                      ///< Snap step in use, 0 for none
	glm::vec3 start {0.0F};                               ///< What begin() returned
	glm::vec3 start_position {0.0F};                      ///< Node position when the drag started
	glm::quat start_rotation {1.0F, 0.0F, 0.0F, 0.0F};    ///< Node rotation when the drag started
};

/// Handles for one node type, implement it in the extension that owns the type
class TOAST_API INodeHandles {
public:
	virtual ~INodeHandles() = default;

	/**
	 * @brief Lists the handles to show for @p node
	 * @param node  The node
	 * @param out   Slots to fill
	 * @return How many slots were filled
	 */
	virtual auto collect(Node& node, std::array<SizeHandle, k_max_size_handles>& out) -> u32 = 0;

	/**
	 * @brief Called when a drag starts, return whatever state the drag needs later (usually the current size)
	 * @param node    The node
	 * @param handle  Handle id
	 * @return Passed back as SizeDrag::start
	 */
	virtual auto begin(Node& node, i8 handle) -> glm::vec3 = 0;

	/**
	 * @brief Optional point the handles are measured from, if it isn't the node's origin
	 * @return The pivot in local space, or nullopt
	 */
	virtual auto pivot(Node& /*node*/) -> std::optional<glm::vec3> { return std::nullopt; }

	/**
	 * @brief How the drag on a handle is measured, axis by default
	 * @return The kind
	 */
	virtual auto kind(Node& /*node*/, i8 /*handle*/) -> DragKind { return DragKind::axis; }

	/**
	 * @brief Applies a drag step to the node
	 * @param node    The node
	 * @param handle  Handle id
	 * @param step    Drag state
	 */
	virtual void drag(Node& node, i8 handle, const SizeDrag& step) = 0;

	/**
	 * @brief Names the reflected field a handle edits, so the editor can record undo and refresh the inspector
	 * @param node    The node
	 * @param handle  Handle id
	 * @return Field name
	 */
	virtual auto field(Node& node, i8 handle) -> const char* = 0;
};

namespace _detail {

/**
 * @brief Stores a handles implementation with its type test, use registerNodeHandles() instead
 * @param matches  Returns true for nodes the handles apply to
 * @param handles  The implementation
 */
TOAST_API void registerHandles(std::function<bool(Node&)> matches, std::unique_ptr<INodeHandles> handles);

}

/**
 * @brief Registers @p handles for nodes of type @p T and types derived from it
 *
 * The first registration that matches a node wins, so register derived
 * types before their bases. Registrations go away when the extension unloads.
 *
 * @tparam T        Node type
 * @param handles   The implementation
 */
template<typename T>
void registerNodeHandles(std::unique_ptr<INodeHandles> handles) {
	_detail::registerHandles([](Node& node) { return dynamic_cast<T*>(&node) != nullptr; }, std::move(handles));
}

/**
 * @brief Finds the handles for @p node
 * @param node  The node
 * @return The first matching implementation, or null
 */
TOAST_API auto nodeHandlesFor(Node& node) -> INodeHandles*;

}

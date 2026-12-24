/**
 * @file node_3d.hpp
 * @author Xein
 * @date 07 Jun 2026
 * @brief A node that exists in the world with a position, rotation and scale
 * @ingroup api_world
 */

#pragma once

#include "box.hpp"
#include "node.hpp"

#include <optional>
#include <toast/types.hpp>
#include <vector>

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/matrix_decompose.hpp>

namespace toast {

/**
 * @brief A node that exists in the world with a position, rotation and scale
 *
 * Toast Engine is Z-up and Y-forward: world_up is +Z, world_forward is +Y, world_right is +X.
 *
 * You can write either the local fields (`position`, `rotation`, `scale`) or the world ones (`world_position`, ...).
 * Neither applies immediately. syncTransform() compares both against what it saw last time and works out which side
 * you changed: a local edit recomposes the matrices, a world edit is converted back into local values. The World
 * syncs every Node3D once per frame, between early_tick and tick, parents first. Between syncs the other side and
 * the matrices are stale; call syncWorldTransform() if you need fresh values right away.
 *
 * The transform parent is the nearest Node3D ancestor, skipping plain Nodes in between. It's looked up in `init()`,
 * which also registers a tick dependency on it, so a Node3D ticks after its transform parent. A chain of N nested
 * Node3Ds that all tick is therefore N waves deep. If the parent doesn't tick at all, the scheduler drops it and the
 * ordering with it.
 *
 * Every Node3D is 1120 bytes (MSVC x64): the 776-byte Node plus six 16-byte-aligned transform values, their six
 * "previous" copies and two 4x4 matrices.
 *
 * @code
 * void Mover::tick() {
 *     position += forward() * speed * static_cast<f32>(Time::delta());   // local space; synced next frame
 * }
 * @endcode
 */
class [[ToastNode, Color("Red")]] TOAST_API Node3D : public Node {
	friend class INodeOwner;

public:
	// clang-format off
	/// Position relative to the transform parent, in meters
	[[Reflect, Unit("m")]] alignas(16) mutable glm::vec3 position = glm::vec3(0.0f);
	/// Rotation relative to the transform parent
	[[Reflect, Unit("°")]] alignas(16) mutable glm::quat rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
	/// Scale relative to the transform parent, values within 0.001 of a whole number are snapped on load
	[[Reflect]]            alignas(16) mutable glm::vec3 scale = glm::vec3(1.0f);

	/// World-space position, not saved, writing it moves the node at the next sync
	[[Reflect, NoSerialize, Unit("m"), Group("World Transform")]] alignas(16) mutable glm::vec3 world_position = glm::vec3(0.0f);
	/// World-space rotation, not saved, writing it rotates the node at the next sync
	[[Reflect, NoSerialize, Unit("°"), Group("World Transform")]] alignas(16) mutable glm::quat world_rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
	/// World-space scale, decomposed from the world matrix, so it's only exact without skew, not saved
	[[Reflect, NoSerialize, Group("World Transform")]]            alignas(16) mutable glm::vec3 world_scale = glm::vec3(1.0f);
	// clang-format on

	/**
	 * @brief Rotates the node so its forward (+Y) axis points at `target`
	 *
	 * Uses the local `position`, so it's only exact when the node's parent space is the world (no transform parent,
	 * or one at the origin with no rotation). Does nothing if the target is within 0.1 mm.
	 *
	 * @param target Point to face, in the parent's space
	 * @param up     Preferred up vector; +X is used instead when it's almost parallel to the view direction
	 */
	void lookAt(glm::vec3 target, glm::vec3 up = {0.0f, 0.0f, 1.0f});

	/**
	 * @brief Turns the node around Z only so it faces `target`, keeping it upright, good for characters and turrets
	 * @param target Point to face, in the parent's space; nothing happens if it's straight above or below
	 */
	void lookAtZ(glm::vec3 target);

	/**
	 * @brief Returns the node's up axis (+Z) in world space, as of the last sync
	 * @return Unit vector
	 */
	[[nodiscard]]
	auto up() const -> glm::vec3;

	/**
	 * @brief Returns the node's forward axis (+Y) in world space, as of the last sync
	 * @return Unit vector
	 */
	[[nodiscard]]
	auto forward() const -> glm::vec3;

	/**
	 * @brief Reconciles local and world values with the matrices
	 *
	 * Local changes win if both sides changed. The transform parent's matrix is used as it is; it isn't synced
	 * first. Marks Node3D children dirty when the world matrix changed.
	 *
	 * Not thread-safe: it writes mutable state. Only call it on your own node, or from the main thread
	 */
	void syncTransform() const;

	/**
	 * @brief Sets the world position and rotation directly, the fast path for physics write-back
	 *
	 * When the transform parent's matrix is a clean similarity (uniform scale, orthogonal, no perspective) the local
	 * values are solved in closed form without matrix decomposition. Otherwise, or when local values were edited
	 * since the last sync, it falls back to writing the world fields and calling syncTransform().
	 *
	 * @param new_position World position
	 * @param new_rotation World rotation
	 */
	void applyWorldPose(const glm::vec3& new_position, const glm::quat& new_rotation) const;

	/// Syncs every transform parent up the chain, then this node, so the world values are current right now
	void syncWorldTransform() const;

	/**
	 * @brief Finds the nearest Node3D ancestor again and moves the tick dependency to it
	 *
	 * `init()` calls it, and so does the World when it reparents a node (INodeOwner::refreshTransformParents()). The
	 * node keeps its local transform, not its world pose: the world fields are put back to the last sync so they don't
	 * read as an edit, and the next sync rebuilds the world values from the new parent. Set the world fields after the
	 * move if you want the node to stay where it was on screen. If you move a node some other way, call this yourself.
	 */
	void refreshTransformParent();

	/**
	 * @brief Returns the local matrix (translation, rotation, scale) as of the last sync
	 * @return The matrix, owned by the node
	 */
	[[nodiscard]]
	auto getTransform() const noexcept -> const glm::mat4&;

	/**
	 * @brief Returns the world matrix as of the last sync
	 * @return The matrix, owned by the node
	 */
	[[nodiscard]]
	auto getWorldTransform() const noexcept -> const glm::mat4&;

	/// Called by the editor after a gizmo or inspector edit moved the node override to react (for example, to rebuild colliders)
	virtual void onEditorTransformChanged() { }

	static constexpr glm::vec3 world_up = {0.0f, 0.0f, 1.0f};         ///< +Z
	static constexpr glm::vec3 world_forward = {0.0f, 1.0f, 0.0f};    ///< +Y
	static constexpr glm::vec3 world_right = {1.0f, 0.0f, 0.0f};      ///< +X

protected:
	/// Finds the transform parent and registers the tick dependency on it; runs before any derived `init()`
	void init();

private:
	/// Flags every Node3D whose transform parent is this one, looking through plain Nodes in between
	void markDependantsDirty() const;

	/// The world matrix must be recomputed at the next sync
	mutable bool m_dirty_world = true;
	/// Nearest Node3D ancestor, or empty for a top-level Node3D
	Box<Node3D> m_transform_parent;

	/// `position` as of the last sync
	alignas(16) mutable glm::vec3 m_previous_position = glm::vec3(0.0f);
	/// `rotation` as of the last sync
	alignas(16) mutable glm::quat m_previous_rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
	/// `scale` as of the last sync
	alignas(16) mutable glm::vec3 m_previous_scale = glm::vec3(1.0f);
	/// `world_position` as of the last sync
	alignas(16) mutable glm::vec3 m_previous_world_position = glm::vec3(0.0f);
	/// `world_rotation` as of the last sync
	alignas(16) mutable glm::quat m_previous_world_rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
	/// `world_scale` as of the last sync
	alignas(16) mutable glm::vec3 m_previous_world_scale = glm::vec3(1.0f);

	mutable glm::mat4 m_transform = glm::mat4(1.0f);          ///< Local matrix
	mutable glm::mat4 m_world_transform = glm::mat4(1.0f);    ///< World matrix
};

}

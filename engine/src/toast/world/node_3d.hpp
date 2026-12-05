/**
 * @file node_3d.hpp
 * @author Xein
 * @date 07 Jun 2026
 *
 * @brief Node with 3D spatial transforms
 */

#pragma once
#include "box.hpp"
#include "node.hpp"
#include "toast/physics/raycast.hpp"

#include <optional>
#include <vector>

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/matrix_decompose.hpp>

namespace toast {

class [[ToastNode, Color("Red")]] TOAST_API Node3D : public Node {
	friend class INodeOwner;

public:
	// clang-format off
	[[Reflect, Unit("m")]] alignas(16) mutable glm::vec3 position = glm::vec3(0.0f);
	[[Reflect, Unit("°")]] alignas(16) mutable glm::quat rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
	[[Reflect]]            alignas(16) mutable glm::vec3 scale = glm::vec3(1.0f);

	[[Reflect, NoSerialize, Unit("m"), Group("World Transform")]] alignas(16) mutable glm::vec3 world_position = glm::vec3(0.0f);
	[[Reflect, NoSerialize, Unit("°"), Group("World Transform")]] alignas(16) mutable glm::quat world_rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
	[[Reflect, NoSerialize, Group("World Transform")]]            alignas(16) mutable glm::vec3 world_scale = glm::vec3(1.0f);
	// clang-format on

	/**
	 * @brief The nearest thing a ray from this node hits
	 * @param dir Where the ray goes
	 * @param offset Where the ray starts
	 * @param max_distance How far the ray goes
	 * @param ignore_self Ignores colision from this node or a children
	 */
	[[Reflect]]
	auto raycast(
	    glm::vec3 dir, glm::vec3 offset = glm::vec3(0.0f), float max_distance = -1.0f, bool ignore_self = true,
	    const std::vector<int>& layers = std::vector<int> {}
	) const -> std::optional<physics::RayHit>;

	/**
	 * @brief Up to @p max_hits things collisions
	 * @see raycast for the other arguments
	 */
	[[Reflect]]
	auto raymulticast(
	    glm::vec3 dir, glm::vec3 offset = glm::vec3(0.0f), float max_distance = -1.0f, int max_hits = -1, bool ignore_self = true,
	    const std::vector<int>& layers = std::vector<int> {}
	) const -> std::vector<physics::RayHit>;

	/**
	 * @brief Everything on the line between two points, nearest to @p from first
	 * @param from Start of the line in world space
	 * @param to End of the line in world space
	 * @param max_hits How many to look for
	 */
	[[Reflect]]
	auto linecast(
	    glm::vec3 from, glm::vec3 to, int max_hits = -1, bool ignore_self = true,
	    const std::vector<int>& layers = std::vector<int> {}
	) const -> std::vector<physics::RayHit>;

	/**
	 * @brief Orients the node so its forward axis points at a world-space target
	 * @param target World-space point to look at
	 * @param up World-space up vector; defaults to +Z
	 */
	void lookAt(glm::vec3 target, glm::vec3 up = {0.0f, 0.0f, 1.0f});

	/**
	 * @brief lookAt() constrained to the XY plane; the node faces the target with no roll
	 * @param target World-space point to face; the Z component is ignored
	 */
	void lookAtZ(glm::vec3 target);

	/**
	 * @return Up vector of the current object in world space
	 */
	[[nodiscard]]
	auto up() const -> glm::vec3;

	/**
	 * @return Forward vector of the current object in world space
	 */
	[[nodiscard]]
	auto forward() const -> glm::vec3;

	void syncTransform() const;

	void applyWorldPose(const glm::vec3& new_position, const glm::quat& new_rotation) const;

	void syncWorldTransform() const;

	void refreshTransformParent();

	[[nodiscard]]
	auto getTransform() const noexcept -> const glm::mat4&;

	[[nodiscard]]
	auto getWorldTransform() const noexcept -> const glm::mat4&;

	virtual void onEditorTransformChanged() { }

	static inline const glm::vec3 world_up = {0.0f, 0.0f, 1.0f};         /// Z axis
	static inline const glm::vec3 world_forward = {0.0f, 1.0f, 0.0f};    /// Y axis
	static inline const glm::vec3 world_right = {1.0f, 0.0f, 0.0f};      /// X axis

protected:
	void init();

private:
	void markDependantsDirty() const;

	mutable bool m_dirty_world = true;
	Box<Node3D> m_transform_parent;

	alignas(16) mutable glm::vec3 m_previous_position = glm::vec3(0.0f);
	alignas(16) mutable glm::quat m_previous_rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
	alignas(16) mutable glm::vec3 m_previous_scale = glm::vec3(1.0f);
	alignas(16) mutable glm::vec3 m_previous_world_position = glm::vec3(0.0f);
	alignas(16) mutable glm::quat m_previous_world_rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
	alignas(16) mutable glm::vec3 m_previous_world_scale = glm::vec3(1.0f);

	mutable glm::mat4 m_transform = glm::mat4(1.0f);
	mutable glm::mat4 m_world_transform = glm::mat4(1.0f);
};

}

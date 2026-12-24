/**
 * @file node_3d.cpp
 * @ingroup api_world
 */

#include "node_3d.hpp"

#include "world.hpp"

#include <cmath>

namespace toast {

namespace _detail {

/**
 * @brief Builds a TRS matrix: rotation (normalized), each axis scaled, then translation
 * @param transform Output matrix
 * @param position  Translation
 * @param rotation  Rotation
 * @param scale     Per-axis scale
 */
static void composeTransform(glm::mat4& transform, glm::vec3 position, glm::quat rotation, glm::vec3 scale) {
	transform = glm::mat4_cast(glm::normalize(rotation));
	transform[0] *= scale.x;
	transform[1] *= scale.y;
	transform[2] *= scale.z;
	transform[3] = glm::vec4(position, 1.0f);
}

/**
 * @brief Splits a matrix into position, rotation and scale, surviving zero-scale axes
 *
 * `glm::decompose` fails on a singular matrix. One collapsed axis is patched with the cross product of the other two
 * so a rotation can still be recovered, and its scale is reported as 0. Two or more collapsed axes give identity
 * rotation and the column lengths as scale.
 *
 * @param transform The matrix
 * @param position  Output translation
 * @param rotation  Output rotation, normalized
 * @param scale     Output scale
 */
static void decomposeTransform(const glm::mat4& transform, glm::vec3& position, glm::quat& rotation, glm::vec3& scale) {
	// an axis counts as collapsed when its squared length is under 1e-12
	glm::mat4 patched = transform;
	std::array<bool, 3> collapsed {};
	int collapsed_count = 0;
	for (int axis = 0; axis < 3; ++axis) {
		collapsed[axis] = glm::dot(glm::vec3(transform[axis]), glm::vec3(transform[axis])) < 1.0e-12f;
		collapsed_count += collapsed[axis] ? 1 : 0;
	}
	if (collapsed_count == 1) {
		for (int axis = 0; axis < 3; ++axis) {
			if (collapsed[axis]) {
				patched[axis] = glm::vec4(glm::cross(glm::vec3(transform[(axis + 1) % 3]), glm::vec3(transform[(axis + 2) % 3])), 0.0f);
			}
		}
	} else if (collapsed_count > 1) {
		position = glm::vec3(transform[3]);
		rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		for (int axis = 0; axis < 3; ++axis) {
			scale[axis] = glm::length(glm::vec3(transform[axis]));
		}
		return;
	}

	glm::vec3 skew;
	glm::vec4 perspective;
	glm::decompose(patched, scale, rotation, position, skew, perspective);
	rotation = glm::normalize(rotation);
	for (int axis = 0; axis < 3; ++axis) {
		if (collapsed[axis]) {
			scale[axis] = 0.0f;
		}
	}
}

}

using namespace _detail;

void Node3D::lookAt(glm::vec3 target, glm::vec3 up) {
	ZoneScoped;
	ZoneNameF("%s::lookAt()", name().data());

	glm::vec3 forward = target - position;

	// target is at the exact same position
	if (glm::length(forward) < 0.0001f) {
		return;
	}
	forward = glm::normalize(forward);

	if (glm::abs(glm::dot(forward, up)) > 0.999f) {
		up = glm::vec3(1.0f, 0.0f, 0.0f);
	}
	glm::vec3 right = glm::normalize(glm::cross(forward, up));

	glm::vec3 true_up = glm::cross(right, forward);

	glm::mat3 rot_mat;
	rot_mat[0] = right;
	rot_mat[1] = forward;
	rot_mat[2] = true_up;
	rotation = glm::quat_cast(rot_mat);
}

void Node3D::lookAtZ(glm::vec3 target) {
	ZoneScoped;
	ZoneNameF("%s::lookAtZ()", name().data());

	glm::vec3 forward = target - position;
	forward.z = 0.0f;

	// target is directly above or below
	if (glm::length(forward) < 0.0001f) {
		return;
	}
	forward = glm::normalize(forward);

	glm::vec3 up_axis = glm::vec3(0.0f, 0.0f, 1.0f);

	glm::vec3 right = glm::normalize(glm::cross(forward, up_axis));

	glm::mat3 rot_mat;
	rot_mat[0] = right;
	rot_mat[1] = forward;
	rot_mat[2] = up_axis;
	rotation = glm::quat_cast(rot_mat);
}

auto Node3D::up() const -> glm::vec3 {
	return world_rotation * world_up;
}

auto Node3D::forward() const -> glm::vec3 {
	return world_rotation * world_forward;
}

void Node3D::syncTransform() const {
	// change detection is by exact comparison with the values seen at the last sync
	// there are no setters, so this is how a write to either side is noticed
	const bool local_changed = position != m_previous_position || rotation != m_previous_rotation || scale != m_previous_scale;
	const bool world_changed_by_user = world_position != m_previous_world_position || world_rotation != m_previous_world_rotation ||
	                                   world_scale != m_previous_world_scale;
	const glm::mat4 parent_mat = m_transform_parent.exists() ? m_transform_parent->m_world_transform : glm::mat4(1.0f);

	if (local_changed) {
		composeTransform(m_transform, position, rotation, scale);

		m_previous_position = position;
		m_previous_rotation = rotation;
		m_previous_scale = scale;
		m_dirty_world = true;
	}

	// a world edit is applied as a delta on top of the pose the (possibly just updated) local values give
	// tat way a local edit and a world edit in the same frame both take effect instead of one overwriting the other
	// the desired world pose is then pulled back into the parent's space and decomposed into local values
	if (world_changed_by_user) {
		glm::vec3 base_world_position;
		glm::quat base_world_rotation;
		glm::vec3 base_world_scale;
		decomposeTransform(parent_mat * m_transform, base_world_position, base_world_rotation, base_world_scale);

		const glm::vec3 world_position_delta = world_position - m_previous_world_position;
		const glm::quat world_rotation_delta = glm::normalize(world_rotation * glm::inverse(m_previous_world_rotation));
		const glm::vec3 world_scale_delta = world_scale - m_previous_world_scale;

		const glm::vec3 desired_world_position = base_world_position + world_position_delta;
		const glm::quat desired_world_rotation = glm::normalize(world_rotation_delta * base_world_rotation);
		const glm::vec3 desired_world_scale = base_world_scale + world_scale_delta;

		glm::mat4 desired_world;
		composeTransform(desired_world, desired_world_position, desired_world_rotation, desired_world_scale);

		const glm::mat4 desired_local = glm::inverse(parent_mat) * desired_world;
		const glm::vec3 scale_before = scale;
		decomposeTransform(desired_local, position, rotation, scale);
		for (int axis = 0; axis < 3; ++axis) {
			// matrix round trip drifts a little each time
			if (std::abs(scale[axis] - scale_before[axis]) <= 1.0e-5f * std::abs(scale_before[axis])) {
				scale[axis] = scale_before[axis];
			}
		}
		composeTransform(m_transform, position, rotation, scale);

		m_previous_position = position;
		m_previous_rotation = rotation;
		m_previous_scale = scale;
		m_dirty_world = true;
	}

	// rebuild the world matrix and the world fields when anything changed here or a parent marked us dirty, then
	// pass the dirtiness on to Node3D children
	const bool world_changed = m_dirty_world;
	if (m_dirty_world) {
		m_world_transform = parent_mat * m_transform;

		decomposeTransform(m_world_transform, world_position, world_rotation, world_scale);
		m_previous_world_position = world_position;
		m_previous_world_rotation = world_rotation;
		m_previous_world_scale = world_scale;
		m_dirty_world = false;
	}

	if (world_changed) {
		markDependantsDirty();
	}
}

void Node3D::markDependantsDirty() const {
	auto mark_dependants = [this](const Node& node, auto&& self) -> void {
		for (const auto& child : node.children()) {
			if (auto child3d = child.as<Node3D>()) {
				if (child3d->m_transform_parent.exists() && &*child3d->m_transform_parent == this) {
					child3d->m_dirty_world = true;
				}
			} else {
				self(*child, self);
			}
		}
	};
	mark_dependants(*this, mark_dependants);
}

void Node3D::applyWorldPose(const glm::vec3& new_position, const glm::quat& new_rotation) const {
	// the closed-form path assumes nothing else changed since the last sync; pending edits go through the general sync
	const bool local_changed = position != m_previous_position || rotation != m_previous_rotation || scale != m_previous_scale;
	const bool scale_edited = world_scale != m_previous_world_scale;
	const auto fallback = [&] {
		world_position = new_position;
		world_rotation = new_rotation;
		syncTransform();
	};
	if (local_changed || scale_edited || m_dirty_world) {
		fallback();
		return;
	}

	// Read the parent matrix as translation + rotation + one uniform scale
	// That only works for a similarity transform: equal column lengths, orthogonal columns, affine bottom row, no mirroring
	// Anything else falls back
	glm::vec3 parent_position(0.0f);
	glm::quat parent_rotation(1.0f, 0.0f, 0.0f, 0.0f);
	float parent_scale = 1.0f;
	if (m_transform_parent.exists()) {
		const glm::mat4& parent = m_transform_parent->m_world_transform;
		const glm::vec3 x(parent[0]);
		const glm::vec3 y(parent[1]);
		const glm::vec3 z(parent[2]);
		const float sx = glm::length(x);
		const float sy = glm::length(y);
		const float sz = glm::length(z);
		constexpr float k_tolerance = 1.0e-4f;
		const bool uniform = sx > 1.0e-6f && std::abs(sx - sy) <= k_tolerance * sx && std::abs(sx - sz) <= k_tolerance * sx;
		const bool orthogonal = std::abs(glm::dot(x, y)) <= k_tolerance * sx * sx &&
		                        std::abs(glm::dot(x, z)) <= k_tolerance * sx * sx &&
		                        std::abs(glm::dot(y, z)) <= k_tolerance * sx * sx;
		const bool affine = parent[0][3] == 0.0f && parent[1][3] == 0.0f && parent[2][3] == 0.0f && parent[3][3] == 1.0f;
		const glm::mat3 basis(x / sx, y / sx, z / sx);
		if (not uniform || not orthogonal || not affine || glm::determinant(basis) <= 0.0f) {
			fallback();
			return;
		}
		parent_scale = sx;
		parent_rotation = glm::normalize(glm::quat_cast(basis));
		parent_position = glm::vec3(parent[3]);
	}

	// invert the similarity: local = R^-1 * (world - T) / s
	// Both matrices are recomposed and every "previous" value updated, so
	// the next syncTransform() sees no change and skips the decomposition
	const glm::quat world_rot = new_rotation;
	const glm::quat inverse_parent = glm::conjugate(parent_rotation);
	position = (inverse_parent * (new_position - parent_position)) / parent_scale;
	rotation = glm::normalize(inverse_parent * world_rot);
	scale = world_scale / parent_scale;
	composeTransform(m_transform, position, rotation, scale);
	composeTransform(m_world_transform, new_position, world_rot, world_scale);

	world_position = new_position;
	world_rotation = world_rot;
	m_previous_position = position;
	m_previous_rotation = rotation;
	m_previous_scale = scale;
	m_previous_world_position = world_position;
	m_previous_world_rotation = world_rotation;
	m_previous_world_scale = world_scale;
	markDependantsDirty();
}

void Node3D::syncWorldTransform() const {
	if (m_transform_parent.exists()) {
		m_transform_parent->syncWorldTransform();
	}
	syncTransform();
}

auto Node3D::getTransform() const noexcept -> const glm::mat4& {
	return m_transform;
}

auto Node3D::getWorldTransform() const noexcept -> const glm::mat4& {
	return m_world_transform;
}

void Node3D::init() {
	refreshTransformParent();
}

void Node3D::refreshTransformParent() {
	if (m_transform_parent.exists()) {
		m_owner->unregisterDependency(*m_transform_parent, *this);
	}
	// restore the world fields to what the last sync produced, so the next sync doesn't mistake them for user edits
	m_transform_parent = {};
	m_dirty_world = true;
	world_position = m_previous_world_position;
	world_rotation = m_previous_world_rotation;
	world_scale = m_previous_world_scale;
	for (Box<Node> p = parentInternal(); p.exists(); p = p->parentInternal()) {
		if (Box<Node3D> target = p.as<Node3D>(); target.exists()) {
			m_transform_parent = target;
			// we hold a reference to the transform parent, so it must tick before us
			m_owner->registerDependency(*target, *this);
			break;
		}
	}
}

}

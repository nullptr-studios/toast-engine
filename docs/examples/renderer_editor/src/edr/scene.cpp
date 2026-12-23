/**
 * @file scene.cpp
 * @brief The tracked node lists and the per-frame copy of the scene.
 */

#include "edr/scene.hpp"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <limits>
#include <mutex>
#include <toast/world/box.hpp>
#include <toast/world/node_owner.hpp>
#include <toast/world/picking.hpp>
#include <unordered_set>

namespace edr {

namespace _detail {

//! [scene_registry]
// init() runs on a loader thread when a scene loads asynchronously, destroy()
// on the main thread, and gatherScene() on the main thread every frame. One
// mutex covers both lists.
static std::mutex g_mutex;
// Boxes, not raw pointers: when a node is freed without destroy() having run
// (its owner was torn down, say), the Box reads exists() == false instead of dangling.
static std::vector<toast::Box<toast::Node>> g_cubes;
static std::vector<toast::Box<toast::Node>> g_cameras;

static void track(std::vector<toast::Box<toast::Node>>& list, toast::Node& node) {
	const std::scoped_lock lock(g_mutex);
	list.push_back(node.box());
}

static void untrack(std::vector<toast::Box<toast::Node>>& list, toast::Node& node) {
	const std::scoped_lock lock(g_mutex);
	const toast::Box<toast::Node> box = node.box();
	std::erase(list, box);
}

//! [scene_registry]

//! [scene_filter]
/// True when the node is in a live tree, enabled, and its owner is one we draw.
static auto drawable(const toast::Node& node, const toast::INodeOwner* only) -> bool {
	if (only != nullptr && node.owner() != only) {
		return false;
	}
	const toast::NodeState state = node.state();
	if (state != toast::NodeState::root && state != toast::NodeState::global) {
		return false;
	}
	return node.enabled() && node.participatesIn(toast::NodeOwnerParticipation::render);
}

//! [scene_filter]

}

using namespace _detail;

void Camera::init() {
	track(g_cameras, *this);
}

void Camera::destroy() {
	untrack(g_cameras, *this);
}

void Cube::init() {
	track(g_cubes, *this);
}

void Cube::destroy() {
	untrack(g_cubes, *this);
}

//! [scene_pick]
auto pickCube(const toast::Box<toast::Node>& root, glm::vec3 origin, glm::vec3 direction) -> std::optional<toast::picking::Hit> {
	if (!root.exists()) {
		return std::nullopt;
	}
	const toast::INodeOwner* owner = root->owner();
	const std::scoped_lock lock(g_mutex);

	std::optional<toast::picking::Hit> best;
	for (const toast::Box<toast::Node>& box : g_cubes) {
		if (!box.exists()) {
			continue;
		}
		const auto& cube = static_cast<const Cube&>(*box);
		if (!drawable(cube, owner)) {
			continue;
		}
		// into the cube's own space, where it's the unit box the renderer draws. An affine map keeps
		// t the same, so the hit distance comes out in the caller's units without converting back
		const glm::mat4 to_local = glm::inverse(cube.getWorldTransform());
		const glm::vec3 o = glm::vec3(to_local * glm::vec4(origin, 1.0F));
		const glm::vec3 d = glm::vec3(to_local * glm::vec4(direction, 0.0F));

		// slab test against [-0.5, 0.5] on each axis
		f32 t_near = 0.0F;
		f32 t_far = std::numeric_limits<f32>::max();
		bool missed = false;
		for (int axis = 0; axis < 3 && !missed; ++axis) {
			if (std::abs(d[axis]) < 1e-8F) {
				missed = o[axis] < -0.5F || o[axis] > 0.5F;
				continue;
			}
			f32 t0 = (-0.5F - o[axis]) / d[axis];
			f32 t1 = (0.5F - o[axis]) / d[axis];
			if (t0 > t1) {
				std::swap(t0, t1);
			}
			t_near = std::max(t_near, t0);
			t_far = std::min(t_far, t1);
			missed = t_near > t_far;
		}
		if (!missed && (!best || t_near < best->t)) {
			best = toast::picking::Hit {.node = box, .t = t_near};
		}
	}
	return best;
}

//! [scene_pick]

//! [scene_gather]
auto gatherScene(const toast::INodeOwner* only) -> SceneFrame {
	SceneFrame frame;
	const std::scoped_lock lock(g_mutex);

	std::erase_if(g_cubes, [](const toast::Box<toast::Node>& box) { return !box.exists(); });
	std::erase_if(g_cameras, [](const toast::Box<toast::Node>& box) { return !box.exists(); });

	frame.boxes.reserve(g_cubes.size());
	for (const toast::Box<toast::Node>& box : g_cubes) {
		const auto& cube = static_cast<const Cube&>(*box);
		if (drawable(cube, only)) {
			// the world matrix as of the owner's last transform update (between early_tick and tick)
			frame.boxes.push_back({.world = cube.getWorldTransform(), .color = cube.color});
			frame.rids.push_back(static_cast<u64>(cube.rid()));
		}
	}

	for (const toast::Box<toast::Node>& box : g_cameras) {
		const auto& camera = static_cast<const Camera&>(*box);
		if (drawable(camera, only)) {
			frame.camera = View {
			  .position = camera.world_position,
			  .rotation = camera.world_rotation,
			  .fov = camera.fov,
			  .near_plane = camera.near_plane,
			  .far_plane = camera.far_plane,
			};
			break;
		}
	}
	return frame;
}

//! [scene_gather]

namespace _detail {

/// Collects the rid of `node` and of everything under it. childrenSnapshot() takes the tree read lock for us.
static void collectSubtree(const toast::Node& node, std::unordered_set<u64>& out) {
	out.insert(static_cast<u64>(node.rid()));
	for (const toast::Box<toast::Node>& child : node.childrenSnapshot()) {
		if (child.exists()) {
			collectSubtree(*child, out);
		}
	}
}

}

//! [scene_secondary]
void appendSecondary(SceneFrame& frame, const toast::INodeOwner* owner, const glm::mat4& transform, const toast::Node* hidden) {
	std::unordered_set<u64> skip;
	if (hidden != nullptr) {
		collectSubtree(*hidden, skip);
	}
	const std::scoped_lock lock(g_mutex);
	for (const toast::Box<toast::Node>& box : g_cubes) {
		if (!box.exists()) {
			continue;
		}
		const auto& cube = static_cast<const Cube&>(*box);
		if (drawable(cube, owner) && !skip.contains(static_cast<u64>(cube.rid()))) {
			frame.boxes.push_back({.world = transform * cube.getWorldTransform(), .color = cube.color});
			frame.rids.push_back(static_cast<u64>(cube.rid()));
		}
	}
}

//! [scene_secondary]

//! [scene_matrices]
auto viewMatrix(const View& view) -> glm::mat4 {
	const glm::vec3 forward = view.rotation * toast::Node3D::world_forward;    // +Y
	const glm::vec3 up = view.rotation * toast::Node3D::world_up;              // +Z
	return glm::lookAt(view.position, view.position + forward, up);
}

auto projectionMatrix(const View& view, f32 aspect) -> glm::mat4 {
	if (view.orthographic) {
		// same extents as editor::projection(): ortho_height meters tall, ortho_height * aspect wide, and
		// clipped half the far distance behind the camera like editor::orthographicNear(), not at near_plane
		const f32 half_height = view.ortho_height * 0.5F;
		return glm::ortho(
		    -half_height * aspect, half_height * aspect, -half_height, half_height, -0.5F * view.far_plane, view.far_plane
		);
	}
	return glm::perspective(glm::radians(view.fov), aspect, view.near_plane, view.far_plane);
}

//! [scene_matrices]

}

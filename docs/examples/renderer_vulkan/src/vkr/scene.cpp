/**
 * @file scene.cpp
 * @brief The tracked node lists and the per-frame copy of the scene.
 */

#include "vkr/scene.hpp"

#include <algorithm>
#include <glm/gtc/matrix_transform.hpp>
#include <mutex>
#include <toast/world/box.hpp>
#include <toast/world/node_owner.hpp>

namespace vkr {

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

//! [scene_matrices]
auto viewMatrix(const View& view) -> glm::mat4 {
	const glm::vec3 forward = view.rotation * toast::Node3D::world_forward;    // +Y
	const glm::vec3 up = view.rotation * toast::Node3D::world_up;              // +Z
	return glm::lookAt(view.position, view.position + forward, up);
}

auto projectionMatrix(const View& view, f32 aspect) -> glm::mat4 {
	// Vulkan's clip space has depth 0..1 and y pointing down, so we ask glm for 0..1 and flip y
	glm::mat4 projection = glm::perspectiveRH_ZO(glm::radians(view.fov), aspect, view.near_plane, view.far_plane);
	projection[1][1] *= -1.0F;
	return projection;
}

//! [scene_matrices]

}

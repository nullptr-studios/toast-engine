// Tutorial 4: a new node type. See docs/pages/tutorials/node-type.md.

#include "follower.hpp"

#include <algorithm>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <toast/debug/draw.hpp>
#include <toast/time.hpp>

namespace follow {

namespace _detail {
// id of our inspector message; any number, unique within this node type
constexpr u8 k_no_target = 1;
}

using namespace _detail;

// [init]
void Follower::init() {
	if (target.exists()) {
		// the target moves in its own tick; make sure that happens before ours
		addDependsOn(*target);
		removeInspectorMessage({.id = k_no_target});
	} else {
		addInspectorMessage(
		    {.severity = toast::NodeMessage::warning, .id = k_no_target, .text = "No target: this node stands still"}
		);
	}
	toast::debug::addDrawer(this, [](toast::Node3D& node) { static_cast<Follower&>(node).drawDebug(); });
}

void Follower::destroy() {
	toast::debug::removeDrawer(this);
}

// [init]

// [tick]
void Follower::tick() {
	if (!target.exists()) {
		return;    // the target was destroyed, or never set
	}
	const glm::vec3 to = target->world_position - world_position;
	distance = glm::length(to);

	if (distance <= stop_distance) {
		if (!m_arrived) {
			m_arrived = true;
			arrived.fire(toast::Box<toast::Node>(target));
		}
		return;
	}
	// a little slack before re-arming, so standing on the edge doesn't fire every frame
	if (distance > stop_distance + 0.5F) {
		m_arrived = false;
	}

	const f32 step = std::min(speed * static_cast<f32>(Time::delta()), distance - stop_distance);
	world_position = world_position + to / distance * step;
	if (face_target) {
		faceAlong(to);
	}
}

// [tick]

// [face]
void Follower::faceAlong(glm::vec3 direction) {
	// turn around Z only (Toast Engine is Z-up, +Y forward), so the follower doesn't tip over on slopes.
	// Node3D::lookAt() does the same but works on the local position; we move in world space.
	direction.z = 0.0F;
	if (glm::length(direction) < 0.0001F) {
		return;
	}
	const glm::vec3 forward = glm::normalize(direction);
	const glm::vec3 up {0.0F, 0.0F, 1.0F};
	world_rotation = glm::quat_cast(glm::mat3(glm::normalize(glm::cross(forward, up)), forward, up));
}

// [face]

// [snap]
void Follower::snap() {
	if (!target.exists()) {
		return;
	}
	const glm::vec3 to = target->world_position - world_position;
	const f32 length = glm::length(to);
	if (length > stop_distance) {
		world_position = world_position + to / length * (length - stop_distance);
	}
}

// [snap]

// [draw]
void Follower::drawDebug() {
	if (target.exists()) {
		toast::debug::arrow(world_position, target->world_position, m_arrived ? toast::debug::green : toast::debug::yellow);
	}
	toast::debug::sphere(world_position, stop_distance, toast::debug::blue);
}

// [draw]

}

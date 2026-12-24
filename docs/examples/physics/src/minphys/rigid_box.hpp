/**
 * @file rigid_box.hpp
 * @brief The node the tutorial simulates: an axis-aligned box that falls and collides.
 */

#pragma once

#include <toast/world/node_3d.hpp>

namespace minphys {

//! [node]
class [[ToastNode, Icon("RigidBody"), Color("Red")]] MINPHYS_API RigidBox : public toast::Node3D {
public:
	[[Reflect, Unit("m")]]
	glm::vec3 half_extents = glm::vec3(0.5F);
	[[Reflect, Unit("m/s")]]
	glm::vec3 velocity = glm::vec3(0.0F);
	[[Reflect, Range(0, 1)]]
	f32 restitution = 0.2F;
	/// Static boxes never move; use them for floors and walls.
	[[Reflect]]
	bool is_static = false;

	void begin();    // joins the simulation when the tree goes live
	void end();      // leaves it again
};

//! [node]

}

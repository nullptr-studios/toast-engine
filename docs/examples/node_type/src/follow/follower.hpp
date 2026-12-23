// Tutorial 4: a new node type. See docs/pages/tutorials/node-type.md.

#pragma once

#include <toast/events/signals.hpp>
#include <toast/world/box.hpp>
#include <toast/world/node_3d.hpp>

namespace follow {

// [class]
class [[ToastNode, Icon("PathFollow"), Color("Blue")]] FOLLOW_API Follower : public toast::Node3D {
public:
	// [fields]
	/// The node to walk towards. Drag one from the hierarchy onto the field.
	[[Reflect]]
	toast::Box<toast::Node3D> target;

	[[Reflect, Unit("m/s"), Range(0, 50)]]
	f32 speed = 3.0F;

	/// Stops this far from the target, so it doesn't sit inside it.
	[[Reflect, Unit("m"), Range(0, 10)]]
	f32 stop_distance = 1.0F;

	/// Turns to face the target while moving.
	[[Reflect]]
	bool face_target = true;

	/// How far away the target is. Shown in the inspector, never saved.
	[[Reflect, ReadOnly, Unit("m")]]
	f32 distance = 0.0F;
	// [fields]

	// [signal]
	/// Fires once each time the follower reaches the target. Argument: the target.
	signals::Signal<toast::Box<toast::Node>> arrived;
	// [signal]

	// [methods]
	/// Teleports onto the stop distance. A button in the inspector, and callable from Lua.
	[[Reflect, Button("Snap to target")]]
	void snap();
	// [methods]

private:
	// [lifecycle]
	void init();    // found by name: no virtual, no override
	void tick();
	void destroy();
	// [lifecycle]

	void faceAlong(glm::vec3 direction);
	void drawDebug();

	bool m_arrived = false;    // so `arrived` fires once per arrival, not every frame
};

// [class]

}

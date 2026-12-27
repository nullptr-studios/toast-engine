// ============================================================
// AUTO-GENERATED FILE - DO NOT MODIFY DIRECTLY
// Changes will not persist
// ============================================================

// The Path node from the gizmos manual page (docs/pages/manual/gizmos.md).

#pragma once

#include <toast/world/node_3d.hpp>
#include <vector>

namespace paths {

/// A list of points in the node's local space, drawn as a line strip.
class [[ToastNode, Icon("Path"), Color("Orange")]] PATHS_API Path : public toast::Node3D {
public:
	/// The points, in the path's local space.
	[[Reflect, Unit("m")]]
	std::vector<glm::vec3> points {
	  {0.0F, 0.0F, 0.0F},
	  {2.0F, 0.0F, 0.0F},
	  {3.0F, 2.0F, 0.0F},
	  {5.0F, 2.0F, 0.0F},
	};

	/// Draws the strip through toast::debug.
	void draw() const;

private:
	void editorTick();    // found by name, like tick()
	void tick();
};

}

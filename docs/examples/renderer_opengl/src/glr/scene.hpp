/**
 * @file scene.hpp
 * @brief The two node types the renderer draws, and the list that tracks them.
 *
 * An extension can't walk every node an owner has (the World isn't exported and
 * INodeOwner keeps its node set to itself), so a renderer keeps track of the
 * node types it knows how to draw. Each Cube and Camera adds itself to a list
 * in init() and leaves it in destroy(). That's the same thing mafia-voxels
 * does for its meshes, lights and cameras.
 */

#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <optional>
#include <toast/world/node_3d.hpp>
#include <vector>

namespace toast {
class INodeOwner;
}

namespace glr {

//! [scene_nodes]
/// Where the picture is taken from. The first enabled camera in a drawn world wins.
class [[ToastNode, Icon("Camera"), Color("Magenta")]] GLR_API Camera : public toast::Node3D {
public:
	[[Reflect, Unit("°"), Range(10, 150)]]
	f32 fov = 70.0F;           ///< Vertical field of view in degrees.
	[[Reflect, Unit("m")]]
	f32 near_plane = 0.1F;     ///< Nearest distance drawn.
	[[Reflect, Unit("m")]]
	f32 far_plane = 500.0F;    ///< Farthest distance drawn.

private:
	void init();
	void destroy();
};

/// A unit cube (from -0.5 to 0.5 on each axis) placed, rotated and scaled by the node's transform.
class [[ToastNode, Icon("BoxMesh"), Color("Orange")]] GLR_API Cube : public toast::Node3D {
public:
	[[Reflect, Color]]
	glm::vec4 color {0.85F, 0.55F, 0.25F, 1.0F};    ///< Surface color; alpha is ignored.

private:
	void init();
	void destroy();
};

//! [scene_nodes]

/// A camera reduced to what drawing needs. Identity rotation looks down +Y with +Z up, like every Node3D.
struct View {
	glm::vec3 position {0.0F};
	glm::quat rotation {1.0F, 0.0F, 0.0F, 0.0F};
	f32 fov = 70.0F;
	f32 near_plane = 0.1F;
	f32 far_plane = 500.0F;
};

/// World matrix and color of one cube, laid out the way the instance buffer wants it.
struct BoxInstance {
	glm::mat4 world {1.0F};
	glm::vec4 color {1.0F};
};

/// Everything one frame draws, copied out of the world.
struct SceneFrame {
	std::vector<BoxInstance> boxes;
	std::optional<View> camera;
};

/**
 * @brief Copies the cubes and the camera that should be drawn this frame.
 *
 * Skips nodes that are disabled, in a tree that isn't live (cached, still
 * loading, being destroyed) or in an owner that doesn't render. Drops entries
 * whose node is gone.
 *
 * @param only  Draw only nodes of this owner, or null for every owner that renders.
 * @return The copy; safe to use after the world moves on.
 * @mainthread
 */
auto gatherScene(const toast::INodeOwner* only) -> SceneFrame;

/// View matrix for a camera (OpenGL conventions: right-handed, looking down -Z in view space).
auto viewMatrix(const View& view) -> glm::mat4;

/// Perspective projection with OpenGL's -1..1 depth range.
auto projectionMatrix(const View& view, f32 aspect) -> glm::mat4;

}

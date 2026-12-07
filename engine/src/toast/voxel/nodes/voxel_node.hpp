/**
 * @file voxel_node.hpp
 * @author dario and Xein
 * @date 11 Sep 2026
 * @brief Frontend for a Voxel node
 */

#pragma once
#include "voxel.hpp"

#include <algorithm>
#include <cstdint>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <memory>
#include <optional>
#include <toast/assets/types.hpp>
#include <toast/physics/body.hpp>
#include <toast/physics/collision.hpp>
#include <toast/voxel/stamp.hpp>
#include <toast/voxel/voxel_constants.hpp>
#include <toast/voxel/voxel_edit.hpp>
#include <vector>

namespace assets {
class VoxelModel;
class VoxelPalette;
class PhysicsMaterial;
}

namespace physics {
class Simulator;
}

namespace toast {

namespace _detail {

/** Snaps a position to the voxel it falls in */
[[nodiscard]]
inline auto toVoxel(glm::vec3 pos) noexcept -> glm::ivec3 {
	return {glm::floor(pos)};
}

/** Clamps a script id to a palette id */
[[nodiscard]]
inline auto toId(int id) noexcept -> uint8_t {
	return static_cast<uint8_t>(std::clamp(id, 0, 255));
}

}

/**
 * How the physics body of a voxel node moves
 * @note Pieces that break off a static or kinematic node always become dynamic
 */
enum class SimulationType : uint8_t {
	static_body = 0,    ///< Never moves
	kinematic = 1,      ///< Follows the node transform and pushes other bodies
	dynamic = 2,        ///< Fully simulated
};

/// Which voxels stay on a static or kinematic node when it breaks apart
enum class BreakAnchor : uint8_t {
	bottom_face = 0,      ///< Voxels connected to the model bottom face
	largest_piece = 1,    ///< The biggest connected piece, for props carried by a BoneAttachment
};

struct VoxelPart {
	uint64_t key = 0;
	std::unique_ptr<voxel::Volume> volume;
	std::vector<std::unique_ptr<voxel::Volume>> retired;
	glm::ivec3 origin {0};
	uint32_t revision = 0;
	bool split_pending = false;
	physics::BodyID body;
	physics::ShapeID shape;
	std::vector<uint64_t> outline_rids;

	bool has_pose = false;
	glm::vec3 pose_position {0.0f};
	glm::quat pose_rotation {1.0f, 0.0f, 0.0f, 0.0f};
	float mass = 0.0f;

	[[nodiscard]]
	auto localTransform() const -> glm::mat4 {
		return glm::translate(glm::mat4(1.0f), glm::vec3(origin) * voxel::k_voxel_size);
	}
};

struct VoxelOutlineGhost {
	uint64_t piece_rid = 0;
	std::unique_ptr<voxel::Volume> volume;
	glm::ivec3 origin {0};
	const void* source = nullptr;
	glm::ivec3 source_offset {0};
	uint32_t generation = 0;

	[[nodiscard]]
	auto localTransform() const -> glm::mat4 {
		return glm::translate(glm::mat4(1.0f), glm::vec3(origin) * voxel::k_voxel_size);
	}
};

/**
 * A shape made of voxels that renders and collides
 *
 * It can start from a voxel model or from nothing
 *
 * @c editShape runs every time the shape is rebuilt and can change it however it wants
 * so it is the perfect function for modifying or creating voxels from code
 *
 * Positions are in voxels relative to the node and each voxel is 10 cm
 *
 * Ids are palette colors with 0 meaning the voxel is empty
 */
class [[ToastNode, Icon("BoxMesh")]] TOAST_API VoxelNode : public Voxel {
	friend class physics::Simulator;

public:
	static void refreshQueuedVolumes();
	static void deliverQueuedEvents();

	/** Makes an empty shape */
	VoxelNode() = default;

	/** Makes a shape from a voxel model */
	VoxelNode(assets::Handle<assets::VoxelModel> model) : m_model(std::move(model)) { }

	// Where the shape comes from

	/** @returns The voxel asset */
	[[nodiscard, Reflect]]
	auto getModel() const -> const assets::Handle<assets::VoxelModel>&;

	/** @returns The voxel asset */
	[[nodiscard]]
	auto getModel() -> assets::Handle<assets::VoxelModel>&;

	/** Swaps the model and rebuilds the shape */
	[[Reflect]]
	void setModel(assets::Handle<assets::VoxelModel> model);

	/** The palette that replaces the model colors */
	[[nodiscard, Reflect]]
	auto getPalette() const -> const assets::Handle<assets::VoxelPalette>&;

	/** Replaces the colors the model came with */
	[[Reflect]]
	void setPalette(assets::Handle<assets::VoxelPalette> palette);

	/**
	 * The palette in use as a uid
	 * @return the override first, then the model palette, then 0
	 */
	[[nodiscard, Reflect]]
	auto paletteUid() const -> uint64_t;

	/** The raw loaded model */
	[[nodiscard]]
	auto resolvedModel() const -> const assets::VoxelModel*;

	/** The raw loaded palette in use */
	[[nodiscard]]
	auto resolvedPalette() -> const voxel::Palette*;

	/** The raw physical materials of the palette in use */
	[[nodiscard]]
	auto resolvedMaterialLibrary() -> const voxel::MaterialLibrary*;

	// Building the shape

	/**
	 * @function editShape()
	 * Runs every time the shape is rebuilt so build it here
	 * @note Rebuilds happen on init and when the model or the scripts change
	 * @note Override it in C++ or write it in the Lua script
	 */
	// [[Reflect]]
	// void editShape() { }

	// Reading voxels

	/**
	 * @returns the palette ID at a given position (or 0 if it is empty)
	 */
	[[Reflect]]
	auto getVoxel(glm::vec3 pos) -> int;

	/**
	 * @returns the size of the shape in voxels
	 */
	[[Reflect]]
	auto getSize() -> glm::vec3;

	/**
	 * The lowest and highest solid voxel
	 * @returns an empty list when there are no voxels
	 */
	[[Reflect]]
	auto getBounds() -> std::vector<glm::vec3>;

	/**
	 * @returns how many solid voxels there are
	 */
	[[Reflect]]
	auto getVoxelCount() -> int;

	/**
	 * Turns a world position into a voxel position
	 */
	[[Reflect]]
	auto worldToVoxel(glm::vec3 pos) -> glm::vec3;

	/**
	 * Turns a voxel position into a world position
	 */
	[[Reflect]]
	auto voxelToWorld(glm::vec3 pos) -> glm::vec3;

	// Writing voxels
	//
	// Adding voxels grows the shape on its own
	// Writes with a mode use it to pick what they may overwrite
	//   - replace: Just replaces every voxel
	//   - empty_only: Doesn't touch voxels with a Palette ID different than 0
	//   - solid_only: Doesn't touch empty voxels
	//   - match: Passing an extra palette ID (match_id), it replaces every voxel of that ID

	/** Sets the voxel at pos to id */
	[[Reflect]]
	void setVoxel(glm::vec3 pos, int id);

	/** Empties the voxel at pos */
	[[Reflect]]
	void removeVoxel(glm::vec3 pos);

	/**
	 * Fills the box from min to max with id
	 * @param mode what it is allowed to overwrite
	 * @param match_id the only id that Match overwrites
	 */
	[[Reflect]]
	void fillBox(glm::vec3 min, glm::vec3 max, int id, voxel::WriteMode mode = voxel::WriteMode::replace, int match_id = 0);

	/** Fills a ball around center with id */
	[[Reflect]]
	void fillSphere(glm::vec3 center, float radius, int id, voxel::WriteMode mode = voxel::WriteMode::replace, int match_id = 0);

	/** Fills a flat ended cylinder from a to b with id */
	[[Reflect]]
	void fillCylinder(
	    glm::vec3 a, glm::vec3 b, float radius, int id, voxel::WriteMode mode = voxel::WriteMode::replace, int match_id = 0
	);

	/** Fills a round ended tube from a to b with id */
	[[Reflect]]
	void fillLine(
	    glm::vec3 a, glm::vec3 b, float radius, int id, voxel::WriteMode mode = voxel::WriteMode::replace, int match_id = 0
	);

	/** Empties the box from min to max */
	[[Reflect]]
	void carveBox(glm::vec3 min, glm::vec3 max);

	/** Empties a ball around center */
	[[Reflect]]
	void carveSphere(glm::vec3 center, float radius);

	[[Reflect]]
	void setLayers(int included_layers, int excluded_layers);

	[[Reflect]]
	void includeLayer(int layer, bool value = true);

	[[Reflect]]
	void excludeLayer(int layer, bool value = true);

	/** Empties a flat ended cylinder from a to b */
	[[Reflect]]
	void carveCylinder(glm::vec3 a, glm::vec3 b, float radius);

	/** Empties a round ended tube from a to b */
	[[Reflect]]
	void carveLine(glm::vec3 a, glm::vec3 b, float radius);

	/** Recolors the solid voxels from min to max */
	[[Reflect]]
	void paintBox(glm::vec3 min, glm::vec3 max, int id);

	/** Recolors the solid voxels in a ball */
	[[Reflect]]
	void paintSphere(glm::vec3 center, float radius, int id);

	/** Turns every voxel of one id into another */
	[[Reflect]]
	void replaceId(int from, int to);

	/**
	 * Cuts off everything on one side of a plane
	 * @param side 1 cuts where normal points and minus 1 cuts the other side
	 */
	[[Reflect]]
	void slice(glm::vec3 point, glm::vec3 normal, int side);

	/**
	 * Pulls the flat face at pos out along normal
	 * @param distance how many voxels to move it and negative pushes it in
	 */
	[[Reflect]]
	void extrudeFace(glm::vec3 pos, glm::vec3 normal, int distance);

	/**
	 * Drops a voxel model into the shape at pos
	 * @param rotation snaps to the closest right angle
	 * @note Colors get matched to this palette
	 */
	[[Reflect]]
	void stamp(
	    const assets::Handle<assets::VoxelModel>& asset, glm::vec3 pos, glm::quat rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f),
	    voxel::WriteMode mode = voxel::WriteMode::replace, int match_id = 0
	);

	/**
	 * Copies the voxels from min to max
	 * @returns a region number for paste
	 */
	[[Reflect]]
	auto copy(glm::vec3 min, glm::vec3 max) -> int;

	/**
	 * Pastes a copied region with its corner at pos
	 * @note Empty cells are skipped so it never erases
	 */
	[[Reflect]]
	void paste(int region, glm::vec3 pos, voxel::WriteMode mode = voxel::WriteMode::replace, int match_id = 0);

	/** Forgets every copied region */
	[[Reflect]]
	void clearRegions();

	// Shape signals

	signals::Signal<> rebuilt_shape;            ///< Sent after a rebuild once editShape is done
	signals::Signal<int, glm::vec3> damaged;    ///< Sent when hits remove voxels with how many and where in the world
	signals::Signal<int> broke_apart;           ///< Sent when a piece breaks off with how many voxels it took
	signals::Signal<> emptied;                  ///< Sent when the last voxel is gone

	// Physics

	signals::Signal<toast::Box<toast::Node>> contact_begin;    ///< Sent when it starts touching another body
	signals::Signal<toast::Box<toast::Node>> contact_end;      ///< Sent when it stops touching another body
	signals::Signal<> went_to_sleep;                           ///< Sent when the body falls asleep
	signals::Signal<> woke_up;                                 ///< Sent when the body wakes up

	signals::Signal<> grabbed;                                 ///< Triggered when an object is grabbed

	/** Puts the physics body to sleep */
	[[Reflect]]
	void sleep();

	/** Wakes the physics body up */
	[[Reflect]]
	void wake();

	// Editor

	/**
	 * Opens the VoxelEditor
	 */
	[[Reflect, Button("Edit Voxel"), EditorAction("voxel_editor.open")]]
	void editVoxel() { }

	// Backend

	[[nodiscard]]
	auto volume() -> voxel::Volume*;

	[[nodiscard]]
	auto revision() const noexcept -> uint32_t {
		return m_revision;
	}

	[[nodiscard]]
	auto voxelOrigin() const noexcept -> glm::ivec3 {
		return m_voxel_origin;
	}

	[[nodiscard]]
	auto volumeLocalTransform() const -> glm::mat4;

	[[nodiscard, Reflect]]
	auto localBoundingSphere() const -> glm::vec4;

	[[nodiscard]]
	auto latticePlacement() const -> std::optional<voxel::LatticePlacement>;

	[[nodiscard]]
	auto renderOnly() const noexcept -> bool {
		return render_only;
	}

	[[nodiscard]]
	virtual auto usesParts() const noexcept -> bool {
		return false;
	}

	[[nodiscard]]
	auto parts() const noexcept -> const std::vector<VoxelPart>& {
		return m_parts;
	}

	[[nodiscard]]
	auto partsRevision() const noexcept -> uint32_t {
		return m_parts_revision;
	}

	[[nodiscard]]
	auto outlineGhosts() const noexcept -> const std::vector<VoxelOutlineGhost>& {
		return m_outline_ghosts;
	}

	[[nodiscard]]
	auto ownsBody(physics::BodyID body) const noexcept -> bool;

	[[nodiscard]]
	auto isSolidAtVoxel(glm::ivec3 voxel) -> bool;

	[[nodiscard]]
	auto solidBounds() -> std::optional<voxel::EditBounds>;

	[[nodiscard]]
	auto raycastVoxels(glm::vec3 origin, glm::vec3 direction, float max_t) -> std::optional<voxel::VolumeHit>;

	[[nodiscard]]
	auto getSimulationType() const -> SimulationType {
		return simulation_type;
	}

	void addForce(glm::vec3 force, glm::vec3 offset = {0.0, 0.0, 0.0});

	/** @returns the flat highlight color, alpha 0 when not highlighted */
	[[nodiscard]]
	auto highlightColor() const noexcept -> glm::vec4 {
		return highlighted ? highlight_color : glm::vec4(0.0f);
	}

protected:
	/**
	 * Runs right before editShape on every rebuild, subclasses build their shape here
	 */
	virtual void buildShape() { }

	/**
	 * A hash of everything the shape is built from besides the model
	 */
	[[nodiscard]]
	virtual auto shapeKey() -> uint64_t {
		return 0;
	}

	/** Rebuilds the shape the next time it refreshes */
	void requestRebuild() noexcept {
		m_rebuild_requested = true;
		queueVolumeRefresh();
	}

	/**
	 * True when the subclass builds its shape on other threads and applies it itself
	 * @note Then the editor tick hands over to tickAsyncBuild and a rebuild only asks for one
	 */
	[[nodiscard]]
	virtual auto buildsAsync() -> bool {
		return false;
	}

	virtual void tickAsyncBuild() { }

	void finishShape();

	void init();
	void begin();
	void end();
	void destroy();
	void onEnable();
	void onDisable();
	void editorTick();
	void deliverPendingEvents();
	void queueVolumeRefresh();
	void queueEvents();
	void onReflectedFieldChanged(std::string_view field_name) override;
	void onScriptsReloaded() override;
	void updateInspectorMessages() override;
	void onEditorTransformChanged() override;
	virtual void drawDebug();

	void refreshVolume();
	void releaseVolume();
	void reregisterPhysics();
	void retireVolume();
	void recordDamage(uint32_t count, glm::vec3 index_sum);
	void recordDamage(uint32_t count, glm::vec3 index_sum, glm::ivec3 origin);

	/**
	 * Grows the volume until bounds fit
	 * @returns null when there is no volume and nothing to add or it would get too big
	 */
	auto ensureContains(const voxel::EditBounds& bounds) -> voxel::Volume*;

	/**
	 * Swaps the volume for an empty one that covers exactly bounds, rounded out to bricks
	 * @returns null when it would get too big, the volume is left alone then
	 */
	auto replaceVolume(const voxel::EditBounds& bounds) -> voxel::Volume*;

	/** Grows for local_bounds when asked and then runs kernel on the volume */
	template<typename Kernel>
	void edit(const voxel::EditBounds& local_bounds, bool grows, std::string_view operation, Kernel&& kernel);

	/** Tells physics and the renderer the shape changed */
	void commitEdit(const voxel::EditResult& result, std::string_view operation);

	[[nodiscard]]
	auto toIndex(glm::ivec3 local) const noexcept -> glm::ivec3 {
		return local - m_voxel_origin;
	}

	[[nodiscard]]
	auto toIndex(glm::vec3 local) const noexcept -> glm::vec3 {
		return local - glm::vec3(m_voxel_origin);
	}

	[[nodiscard]]
	auto toIndex(const voxel::EditBounds& local) const noexcept -> voxel::EditBounds {
		return {local.min - m_voxel_origin, local.max - m_voxel_origin};
	}

	struct ActiveContact {
		physics::BodyID other_body;
		toast::Box<toast::Node> other_node;
		uint32_t shape_pair_count = 0;
	};

	[[nodiscard]]
	auto physicsBound() const noexcept -> bool {
		return m_body != physics::BodyID {};
	}

	template<typename Visit>
	void forEachBody(Visit&& visit) {
		if (m_body != physics::BodyID {}) {
			visit(m_body);
		}
		for (const VoxelPart& part : m_parts) {
			if (part.body != physics::BodyID {}) {
				visit(part.body);
			}
		}
	}

	template<typename Visit>
	void forEachShape(Visit&& visit) {
		if (m_shape != physics::ShapeID {}) {
			visit(m_shape);
		}
		for (const VoxelPart& part : m_parts) {
			if (part.shape != physics::ShapeID {}) {
				visit(part.shape);
			}
		}
	}

	void assignBody(physics::BodyID body) noexcept { m_body = body; }

	void assignShape(physics::ShapeID shape) noexcept { m_shape = shape; }

	[[nodiscard]]
	auto bodyID() const noexcept -> physics::BodyID {
		return m_body;
	}

	[[nodiscard]]
	auto shapeID() const noexcept -> physics::ShapeID {
		return m_shape;
	}

	void handleContactBegin(physics::BodyID other_body, const toast::Box<toast::Node>& other_node);
	void handleContactEnd(physics::BodyID other_body);

	void applyPhysicsTransform(const glm::vec3& position, const glm::quat& rotation);
	void publishPhysicsState(bool is_awake, const glm::vec3& current_linear_velocity, const glm::vec3& current_angular_velocity);

	// Inspector

	[[Reflect]]
	assets::Handle<assets::VoxelModel> m_model;

	[[Reflect, Name("Palette Override")]]
	assets::Handle<assets::VoxelPalette> m_palette;

	/**
	 * How the body is simulated
	 * @note Whether voxels can break is up to their destruction material
	 */
	[[Reflect, Name("Simulation Type"), Enum("Static", "Kinematic", "Dynamic")]]
	SimulationType simulation_type = SimulationType::dynamic;

	/// Ignored by dynamic nodes, they always keep the largest piece
	[[Reflect, Name("Break Anchor"), Enum("Bottom Face", "Largest Piece")]]
	BreakAnchor break_anchor = BreakAnchor::bottom_face;

	[[Reflect, ReadOnly, Unit("kg")]]
	float mass = 0.0f;

	/// Read when the game starts
	[[Reflect, Group("Physics")]]
	bool render_only = false;

	[[Reflect, Group("Physics"), Layers("excluded"), Name("Layers")]]
	uint32_t included = 1;    // Default

	[[Reflect, Group("Physics"), LayersExcluded]]
	uint32_t excluded = 0;

	[[Reflect, Group("Physics")]]
	bool allow_sleep = true;

	[[Reflect, Group("Physics"), ReadOnly]]
	bool awake = true;

	[[Reflect, Group("Physics")]]
	float gravity_scale = 1.0f;

	/** Works out the center of mass and inertia from the voxels */
	[[Reflect, Group("Physics")]]
	bool auto_mass_center = true;

	[[Reflect, Group("Physics"), Unit("m"), ReadOnly("auto_mass_center")]]
	glm::vec3 center_of_mass = {};

	[[Reflect, Group("Physics"), Unit("kg•m²"), ReadOnly("auto_mass_center")]]
	glm::vec3 inertia = {};

	[[Reflect, Group("Physics"), Subgroup("Drag"), Unit("1/s")]]
	float linear_damping = 0.0f;
	[[Reflect, Group("Physics"), Subgroup("Drag"), Unit("1/s")]]
	float angular_damping = 0.0f;
	[[Reflect, Group("Physics"), Subgroup("Drag")]]
	float drag_scale = 1.0f;

	// this will only affect the velocity on kinematic
	[[Reflect, Group("Physics"), Subgroup("Velocities"), Unit("m/s"), ReadOnly]]
	glm::vec3 linear_velocity = {};
	[[Reflect, Group("Physics"), Subgroup("Velocities"), Unit("rad/s"), ReadOnly]]
	glm::vec3 angular_velocity = {};

	[[Reflect, Group("Physics"), Subgroup("Constant Forces"), Unit("N"), ReadOnly]]
	glm::vec3 constant_force = {};
	[[Reflect, Group("Physics"), Subgroup("Constant Forces"), Unit("N•m"), ReadOnly]]
	glm::vec3 constant_torque = {};

	[[Reflect, Name("Lock X"), Group("Physics"), Subgroup("Position Locks"), ReadOnly]]
	bool lock_pos_x = false;
	[[Reflect, Name("Lock Y"), Group("Physics"), Subgroup("Position Locks"), ReadOnly]]
	bool lock_pos_y = false;
	[[Reflect, Name("Lock Z"), Group("Physics"), Subgroup("Position Locks"), ReadOnly]]
	bool lock_pos_z = false;
	[[Reflect, Name("Lock X"), Group("Physics"), Subgroup("Rotation Locks"), ReadOnly]]
	bool lock_rot_x = false;
	[[Reflect, Name("Lock Y"), Group("Physics"), Subgroup("Rotation Locks"), ReadOnly]]
	bool lock_rot_y = false;
	[[Reflect, Name("Lock Z"), Group("Physics"), Subgroup("Rotation Locks"), ReadOnly]]
	bool lock_rot_z = false;

	[[Reflect, Name("Show AABB"), Group("AABB")]]
	bool show_aabb = false;

	[[Reflect, Color, Name("AABB Color"), Group("AABB")]]
	glm::vec4 aabb_color = glm::vec4(1.0f, 0.75f, 0.15f, 0.6f);

	/** Draws the box filled instead of as lines */
	[[Reflect, Name("Fill Shape"), Group("AABB")]]
	bool aabb_fill = false;

	/** Draws the voxels in a flat color on top of everything, walls included */
	[[Reflect, Group("Highlight")]]
	bool highlighted = false;

	[[Reflect, Color, Group("Highlight")]]
	glm::vec4 highlight_color = glm::vec4(1.0f, 0.2f, 0.2f, 0.6f);

	std::unique_ptr<voxel::Volume> m_volume;
	std::vector<std::unique_ptr<voxel::Volume>> m_retired_volumes;
	std::vector<VoxelPart> m_parts;
	uint32_t m_parts_revision = 0;
	std::vector<VoxelOutlineGhost> m_outline_ghosts;
	bool m_warned_part_edit = false;
	glm::ivec3 m_voxel_origin {0};
	uint32_t m_revision = 0;
	const assets::VoxelModel* m_instanced_from = nullptr;
	assets::Handle<assets::VoxelPalette> m_model_palette;
	std::vector<std::optional<voxel::Region>> m_regions;

	bool m_volume_stale = false;
	bool m_volume_queued = false;
	bool m_events_queued = false;
	bool m_live = false;
	bool m_rebuild_requested = false;
	bool m_edit_shape_pending = false;
	bool m_split_pending = false;
	bool m_building_shape = false;

	struct PendingEvents {
		uint32_t damaged_voxels = 0;
		glm::vec3 damaged_sum {0.0f};
		std::vector<int> broken_pieces;
		bool emptied = false;
	};

	PendingEvents m_pending_events;

	physics::BodyID m_body;
	physics::ShapeID m_shape;
	std::vector<ActiveContact> m_active_contacts;
	bool m_registration_requested = false;

	bool m_registered_proxy = false;
	bool m_debug_visible = false;
	uint64_t m_shape_key = 0;

	uint64_t m_reported_wrong_model = 0;
	uint64_t m_reported_wrong_palette = 0;
};

}

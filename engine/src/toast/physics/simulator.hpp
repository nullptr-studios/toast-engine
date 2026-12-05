/**
 * @file simulator.hpp
 * @author Xein
 * @date 09 Sep 2026
 * @brief This class simulates all of the physics of the project
 */

#pragma once

#include "body.hpp"
#include "broad_phase.hpp"
#include "constraint.hpp"
#include "damage_command.hpp"
#include "debris.hpp"
#include "fragment_extraction.hpp"
#include "joint.hpp"
#include "joint_solver.hpp"
#include "manifold.hpp"
#include "narrow_phase.hpp"
#include "shape.hpp"
#include "shape_query.hpp"
#include "toast/physics/raycast.hpp"
#include "voxel_render.hpp"
#include "voxel_shape_data.hpp"

#if defined(TOAST_DEV_TOOLS)
#include "debug_snapshot.hpp"
#endif

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <glm/glm.hpp>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <toast/events/listener.hpp>
#include <toast/export.hpp>
#include <toast/lock_profiling.hpp>
#include <toast/log.hpp>
#include <toast/voxel/connectivity.hpp>
#include <toast/voxel/nodes/voxel_node.hpp>
#include <toast/world/box.hpp>
#include <toml++/impl/preprocessor.hpp>
#include <unordered_map>
#include <vector>

namespace physics {
class Trigger;

class Rigidbody;
class DynamicRigidbody;
class Collider;
class Joint3D;
struct SimulatorTestAccess;
struct SmashVolume;
struct SmashPieces;
struct QuerySnapshot;

}

namespace physics {

class TOAST_API Simulator {
	friend class Collider;
	friend class Rigidbody;
	friend class DynamicRigidbody;
	friend class toast::VoxelNode;
	friend struct SimulatorTestAccess;

public:
	struct DebugDirtyBrick {
		ShapeID shape;
		glm::ivec3 brick {};
	};

	struct ConnectivityResult {
		ShapeID shape;
		voxel::Connectivity connectivity;
	};

	Simulator();
	~Simulator();
	Simulator(const Simulator&) = delete;
	auto operator=(const Simulator&) -> Simulator& = delete;
	Simulator(Simulator&&) = delete;
	auto operator=(Simulator&&) -> Simulator& = delete;

	void tick();
	void integrate(float dt);

	void drawDebugVisuals() const;

	[[nodiscard]]
	auto createBody(const BodyDescriptor& descriptor) -> BodyID;
	void destroyBody(BodyID body);

	[[nodiscard]]
	auto createJoint(const JointDescriptor& descriptor) -> JointID;
	void destroyJoint(JointID joint);

	[[nodiscard]]
	auto valid(JointID joint) const -> bool;
	[[nodiscard]]

	auto jointState(JointID joint) const -> std::optional<JointState>;
	auto setJointParams(JointID joint, const JointParams& params) -> bool;

	[[nodiscard]]
	auto jointCount() const -> size_t {
		return m_joint_count;
	}

	static void registerJointNode(Joint3D& node);
	static void unregisterJointNode(Joint3D& node);
	static void breakJointNode(Joint3D& node);
	static void repairJointNode(Joint3D& node);

	/// @param layers Only bodies including one of these layers are hit
	static auto raycast(
	    glm::vec3 origin, glm::vec3 direction, float max_distance = -1.0f, BodyID ignored = {}, uint32_t layers = k_all_layers
	) -> std::optional<RayHit>;
	static auto raymulticast(
	    glm::vec3 origin, glm::vec3 direction, float max_distance = -1.0f, int max_hits = -1, BodyID ignored = {},
	    uint32_t layers = k_all_layers
	) -> std::vector<RayHit>;
	static auto linecast(glm::vec3 from, glm::vec3 to, int max_hits = -1, BodyID ignored = {}, uint32_t layers = k_all_layers)
	    -> std::vector<RayHit>;
	[[nodiscard]]
	static auto querySnapshot() -> std::shared_ptr<const QuerySnapshot>;

	[[nodiscard]]
	static auto bodyFor(const toast::Node& node) -> BodyID;

	[[nodiscard]]
	auto valid(BodyID body) const -> bool;
	[[nodiscard]]
	auto state(BodyID body) const -> std::optional<BodyState>;
	[[nodiscard]]
	auto massProperties(BodyID body) const -> std::optional<BodyMassProperties>;

	auto setTransform(BodyID body, const glm::vec3& position, const glm::quat& rotation) -> bool;
	auto setLinearVelocity(BodyID body, const glm::vec3& velocity) -> bool;

	void recordDamage(DamageCommand&& command);
	void applyDamageCommands();
	void applyDamageCommand(const DamageCommand& c);
	void damageArea(const AreaDamage& damage);
	auto explode(const ExplosionDamage& explosion) -> uint32_t;

	auto shootVoxel(
	    const glm::vec3& origin, const glm::vec3& direction, float max_distance, float energy_density, float fracture_radius,
	    const std::optional<FragmentPush>& push = std::nullopt, Hardness max_hardness = k_hardest
	) -> bool;

	auto smashCapsule(
	    const CapsuleShape& capsule, const glm::vec3& position, const glm::quat& rotation, const glm::vec3& sweep,
	    const CapsuleSmash& smash
	) -> uint32_t;

	auto cutVoxel(
	    const glm::vec3& origin, const glm::vec3& direction, float max_distance, float energy_density, float radius, float depth,
	    Hardness max_hardness = k_hardest
	) -> uint32_t;

	[[nodiscard]]
	auto runConnectivityAnalysis() -> std::vector<ConnectivityResult>;

	[[nodiscard]]
	auto debugDirtyBricks() const -> std::span<const DebugDirtyBrick> {
		return m_debug_dirty_bricks;
	}

	/// Counters and phase timings for one tick snapshotted at a safe point for a debug view to read
	struct PhysicsStepProfile {
		std::array<size_t, static_cast<size_t>(NarrowPhasePairType::count)> narrow_pair_candidates = {};
		std::array<double, static_cast<size_t>(NarrowPhasePairType::count)> narrow_pair_time_ms = {};
		size_t narrow_jobs = 0;
		size_t narrow_candidates = 0;
		/// Of narrow_pair_candidates box_voxel/voxel_voxel how many crossed the split threshold
		size_t box_voxel_split_pairs = 0;
		size_t voxel_voxel_split_pairs = 0;
		/// Of resolved voxel-voxel candidates how many had a non-degenerate overlap
		size_t voxel_voxel_resolved_pairs = 0;
		size_t voxel_voxel_nondegenerate_pairs = 0;
		/// Largest estimated_voxels seen this tick regardless of threshold
		size_t box_voxel_max_estimated_voxels = 0;
		size_t voxel_voxel_max_estimated_voxels = 0;
		/// World-space longest axis metres behind box_voxel_max_estimated_voxels
		float box_voxel_max_extent_meters = 0.0f;
		uint32_t brick_pool_allocated = 0;

		size_t narrow_collisions = 0;
		size_t sleeping_pairs_skipped = 0;
		size_t rejected_manifolds = 0;
		size_t contact_points = 0;
		size_t bodies_woken = 0;
		size_t bodies_slept = 0;
		/// Of bodies_woken what woke each sleeper
		size_t woken_by_approach = 0;
		size_t woken_by_racing = 0;
		size_t woken_by_contact_end = 0;
		size_t woken_by_support_loss = 0;
		size_t contact_begins = 0;
		size_t contact_persists = 0;
		size_t contact_ends = 0;
		size_t reused_cached_contacts = 0;
		size_t cold_cached_contacts = 0;
		size_t constraints = 0;
		size_t rejected_constraints = 0;
		size_t warm_started_constraints = 0;
		size_t island_jobs = 0;
		size_t invalid_constraints = 0;
		size_t position_corrections = 0;
		size_t joint_count = 0;
		size_t joints_broken = 0;

		double tick_ms = 0.0;
		double damage_apply_ms = 0.0;
		double connectivity_ms = 0.0;
		double character_step_ms = 0.0;
		double narrow_phase_ms = 0.0;
		double solve_ms = 0.0;

		/// Call counts this tick not character count a movement tick calls trace/fits several times
		size_t character_sweep_calls = 0;
		size_t character_overlap_calls = 0;

		/// solve_ms broken down island_solve_ms is solveIslands itself the rest is bookkeeping around it
		double cache_update_ms = 0.0;
		double wake_groups_ms = 0.0;
		double prepare_constraints_ms = 0.0;
		double build_islands_ms = 0.0;
		double island_solve_ms = 0.0;
		double sleep_update_ms = 0.0;

		size_t body_count = 0;
		/// Enabled dynamic bodies, awake_body_count counts only these
		size_t dynamic_body_count = 0;
		size_t awake_body_count = 0;
		size_t voxel_shape_count = 0;
		size_t manifold_count = 0;

		size_t damage_commands = 0;
		size_t dirty_bricks = 0;
		size_t surface_bricks_repaired = 0;

		size_t connectivity_jobs = 0;
		size_t connectivity_jobs_dispatched = 0;
		size_t connectivity_jobs_stale = 0;
		size_t connectivity_shapes_waiting = 0;

		size_t fragments_spawned = 0;
		size_t fragment_spawn_failures = 0;
		size_t fragments_pending = 0;
		size_t fragments_active = 0;
		size_t fragments_sleep_locked = 0;
		size_t fragments_despawned = 0;
		size_t tunneling_limited = 0;
		size_t reused_contact_pairs = 0;
		size_t fragments_evicted = 0;
		size_t static_splits_spawned = 0;

		/// Peak constraint batch count across islands this tick
		size_t max_constraint_batches = 0;

		/// How many ticks the fixed step accumulator ran this frame since tick_ms above is only the last one
		size_t ticks_this_frame = 1;

		uint32_t brick_pool_capacity = 0;

		/// The accumulator cut this frame catch up burst short on time rather than running out of work
		bool ticks_capped_by_time_budget = false;
	};

	/// The last tick profile is safe to read from another thread between ticks
	[[nodiscard]]
	static auto stepProfile() -> const PhysicsStepProfile&;

#if defined(TOAST_DEV_TOOLS)
	/// Copies the last snapshot taken while physics.debug.window was on, false until there is one
	static auto copyDebugSnapshot(PhysicsDebugSnapshot& out) -> bool;
	/// Islands are rebuilt every tick so the selection is the island's sort_key, cleared once no island has it
	static void setDebugSelectedIsland(std::optional<BodyID> sort_key);
	[[nodiscard]]
	static auto debugSelectedIsland() -> std::optional<BodyID>;
	/// One body boxed in white in the world, cleared once the body is gone
	static void setDebugSelectedBody(std::optional<BodyID> body);
	[[nodiscard]]
	static auto debugSelectedBody() -> std::optional<BodyID>;
#endif

	/// Stamps how many ticks the accumulator ran once it stops catching up for this frame
	static void recordTickBurst(size_t steps, bool time_budget_reached);

	/// Leftover accumulator time as a fraction of one step for blending the last two poses
	static void recordInterpolationAlpha(double alpha);
	[[nodiscard]]
	static auto interpolationAlpha() -> float;

	/// World transform from the tick pose to the blended pose drawn this frame and identity unless dynamic and awake
	[[nodiscard]]
	static auto renderPoseDelta(BodyID id) -> glm::mat4;
	[[nodiscard]]
	static auto renderPoseDelta(const toast::VoxelNode& node) -> glm::mat4;
	[[nodiscard]]
	static auto renderPoseDelta(const toast::VoxelPart& part) -> glm::mat4;

	/// Delta of the dynamic body a node sits below and identity when it follows none
	[[nodiscard]]
	static auto renderPoseDeltaFor(const toast::Node& node) -> glm::mat4;

	/// Once per frame after the ticks so nodes below driven bodies match the tick pose the delta starts from
	static void syncRenderPoses();

	[[nodiscard]]
	static auto shapeWorldBounds(ShapeID shape) -> std::optional<AABB>;

	/// Rigidbody or VoxelNode that owns @c body
	[[nodiscard]]
	static auto nodeFor(BodyID body) -> toast::Box<toast::Node>;

	static void callTick();

	static void bindToThisThread() noexcept;

	[[nodiscard]]
	static auto onSimulatorThread() noexcept -> bool;

	/**
	 * @brief How many requests from other threads are waiting for the simulator thread
	 */
	[[nodiscard]]
	static auto pendingRequests() noexcept -> size_t;

	/// Carries out the requests other threads made, on the simulator thread
	static void runPendingRequests();

	/// Puts a body to sleep or wakes it, from any thread
	static void requestSleep(BodyID id);
	static void requestWake(BodyID id);
	static void registerRigidbody(Rigidbody& node);
	static void unregisterRigidbody(Rigidbody& node);
	static void registerVoxelNode(toast::VoxelNode& node);
	static void unregisterVoxelNode(toast::VoxelNode& node);
	static void registerTrigger(Trigger& node);
	static void unregisterTrigger(Trigger& node);

	/// Force over one fixed step, offset is world space from the center of mass, from any thread
	static void addForce(BodyID body, glm::vec3 force, glm::vec3 offset);

	[[nodiscard]]
	auto overlapCapsule(
	    BodyID ignored, const CapsuleShape& capsule, const glm::vec3& position, const glm::quat& rotation, float min_penetration,
	    std::vector<QueryContact>& contacts
	) const -> bool;
	/// Tests a world-space sphere against enabled physics shapes.
	[[nodiscard]]
	auto overlapSphere(
	    const SphereShape& sphere, const glm::vec3& position, float min_penetration, std::vector<QueryContact>& contacts,
	    std::optional<LayerFilter> layers = std::nullopt
	) const -> bool;
	/// Tests a world-space axis-aligned box against enabled physics shapes.
	[[nodiscard]]
	auto overlapAABB(const AABB& bounds) const -> bool;
	/// Moves a capsule until it would dig into something
	/// @param refine false stops at first iteration, only position is not accurate
	[[nodiscard]]
	auto sweepCapsule(
	    BodyID ignored, const CapsuleShape& capsule, const glm::quat& rotation, const glm::vec3& from, const glm::vec3& to,
	    float skin, bool refine = true
	) const -> SweepHit;
	/// Resizes the capsule collider of a body
	auto setCapsuleShape(BodyID body, const CapsuleShape& capsule) -> bool;
	void moveKinematicBody(BodyID id, const glm::vec3& position, const glm::quat& rotation, const glm::vec3& velocity);
	/// Raises the velocity of a dynamic body along direction
	void pushBody(BodyID id, const glm::vec3& point, const glm::vec3& direction, float speed, float max_impulse);

	[[nodiscard]]
	auto takeDebrisSpawns() -> std::vector<DebrisSpawn>;

	[[nodiscard]]
	auto takeDebrisPushes() -> std::vector<DebrisPush>;

	/// Simulator running the current step, null outside a play session
	[[nodiscard]]
	static auto current() -> Simulator*;

	[[nodiscard]]
	static auto voxelFragmentRecords() -> std::span<const VoxelRenderRecord>;

	static void setWind(const glm::vec3& wind);
	[[nodiscard]]
	static auto wind() -> glm::vec3;
	static void resetWind();

	/// Destroys every body no node owns (fragments, static splits, queued pieces) and the GPU debris, for a scene change
	/// @note Runs as a request when called off the simulator thread
	static void clearUnownedBodies();

private:
	enum class SimulationPhase : uint8_t {
		idle,
		mutation,
		worker_execution,
	};

	class PhaseScope {
	public:
		PhaseScope(Simulator& simulator, SimulationPhase expected, SimulationPhase next);
		~PhaseScope();
		PhaseScope(const PhaseScope&) = delete;
		auto operator=(const PhaseScope&) -> PhaseScope& = delete;

	private:
		Simulator& m_simulator;
		SimulationPhase m_previous;
		SimulationPhase m_active;
	};

	struct ColliderBinding {
		ShapeID shape;
		toast::Box<Collider> node;
	};

	struct NodeBinding {
		BodyID body;
		toast::Box<Rigidbody> node;
		std::vector<ColliderBinding> colliders;
		toast::Box<DynamicRigidbody> dynamic;
		glm::vec3 published_position = glm::vec3(std::numeric_limits<float>::quiet_NaN());
		glm::quat published_rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
	};

	static constexpr uint64_t k_static_revisit = 8;

	struct VoxelNodeBinding {
		BodyID body;
		ShapeID shape;
		toast::Box<toast::VoxelNode> node;
		uint32_t part_hint = 0;
		bool is_part = false;
		bool fixed_body = false;
		bool published_asleep = false;
		uint32_t source_revision = 0;
		uint64_t part_key = 0;
		uint64_t source_model = 0;
		uint64_t source_palette = 0;
	};

	struct SimulationIsland {
		BodyID sort_key;
		std::vector<BodyID> dynamic_bodies;
		std::vector<Constraint> constraints;
		std::vector<size_t> manifold_indices;
		std::vector<uint32_t> joint_indices;
		std::vector<size_t> joint_batch_offsets;

		/// constraints[batch_offsets[i] .. batch_offsets[i + 1]) only share a dynamic body within one body pair run
		/// and each body pair run is contiguous, so a batch can be split anywhere except inside a run
		std::vector<size_t> batch_offsets;
	};

	struct FragmentRecord {
		BodyID body;
		ShapeID shape;
		uint64_t sequence = 0;
		float rest_seconds = 0.0f;
		glm::vec3 rest_center = {};
		glm::quat rest_rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		/// Palette max_emissive below which the glow snaps off, 0 once it has or for a piece with no emissive voxel
		float glow_floor = 0.0f;
	};

	struct PendingFragments {
		ShapeID shape;
		std::vector<DetachedComponent> components;
		size_t cursor = 0;
		std::optional<FragmentPush> push;
	};

	struct RayQuery {
		glm::vec3 origin = {};
		glm::vec3 direction = {};                                       // normalized
		float max_distance = std::numeric_limits<float>::infinity();    // inf for no end
		BodyID ignored;
		uint32_t layers = k_all_layers;                                 // bodies including none of these are not hit
		bool voxels_only = false;
		bool hit_passable = false;                                      // passable materials count as solid
	};

	struct RayContact {
		ShapeID shape;
		BodyID body;
		float distance = 0.0f;
		glm::vec3 normal = {};
		uint8_t palette_index = 0;
	};

	template<typename OnContact>
	auto castRay(const RayQuery& query, OnContact&& on_contact) const -> uint32_t;
	template<typename Source, typename OnContact>
	static auto castRayUsing(const Source& source, const RayQuery& query, OnContact&& on_contact) -> uint32_t;

	/// @returns true if a static body is within @p distance of @p position along @p toward
	[[nodiscard]]
	auto windBlocked(const glm::vec3& position, const glm::vec3& toward, float distance, BodyID ignored) const -> bool;

	void limitTunneling(BodyID id, Body& body, const Shape& shape);
	void limitTunnelingOfFastBodies(std::span<const uint32_t> moved);

	[[nodiscard]]
	static auto makeRayQuery(glm::vec3 origin, glm::vec3 direction, float max_distance, BodyID ignored, uint32_t layers)
	    -> std::optional<RayQuery>;

	[[nodiscard]]
	static auto makeRayHit(const RayQuery& query, const RayContact& contact, toast::Box<toast::Node> node) -> RayHit;

	struct VoxelRayHit {
		ShapeID shape;
		float distance = 0.0f;
	};

	[[nodiscard]]
	static auto colliderFor(BodyID body, ShapeID shape) -> toast::Box<toast::Node>;
	[[nodiscard]]
	auto mainThreadMutationAllowed() const -> bool;

	/// Keeps `work` for the simulator thread
	static void request(std::move_only_function<void()> work);

	void dropRigidbodyBinding(const toast::Box<Rigidbody>& node);
	void dropVoxelBinding(const toast::Box<toast::VoxelNode>& node);

	[[nodiscard]]
	auto createSphere(BodyID owner, const SphereShape& sphere, PhysicsMaterial material) -> ShapeID;
	[[nodiscard]]
	auto createBox(BodyID owner, const BoxShape& box, PhysicsMaterial material) -> ShapeID;
	[[nodiscard]]
	auto createCapsule(BodyID owner, const CapsuleShape& capsule, PhysicsMaterial material) -> ShapeID;
	[[nodiscard]]
	auto createVoxelShape(
	    BodyID owner, const VoxelShape& shape, voxel::Volume& volume, const voxel::Palette& palette,
	    const voxel::MaterialLibrary& materials
	) -> ShapeID;
	[[nodiscard]]
	auto createVoxelShape(
	    BodyID owner, const VoxelShape& shape, voxel::Volume&& volume, const voxel::Palette& palette,
	    const voxel::MaterialLibrary& materials
	) -> ShapeID;
	[[nodiscard]]
	auto createVoxelShape(BodyID owner, toast::VoxelNode& node, toast::VoxelPart* part) -> ShapeID;

	void destroyShape(ShapeID shape);
	[[nodiscard]]
	auto valid(ShapeID shape) const -> bool;
	[[nodiscard]]
	auto tryGetShape(ShapeID shape) -> Shape*;
	[[nodiscard]]
	auto tryGetShape(ShapeID shape) const -> const Shape*;
	[[nodiscard]]
	auto valid(VoxelDataID data) const -> bool;

public:
	[[nodiscard]]
	static auto tryGetVoxelData(VoxelDataID data) -> VoxelShapeData*;

	[[nodiscard]]
	static auto tryGetVoxelDataConst(VoxelDataID data) -> const VoxelShapeData*;

private:
	void destroyVoxelData(VoxelDataID data);

	void rebuildMassProperties(BodyID id);

	[[nodiscard]]
	auto tryGetBody(BodyID body) -> Body*;
	[[nodiscard]]
	auto tryGetBody(BodyID body) const -> const Body*;

	static void integrateBody(BodyID id, Body& body, const glm::vec3& gravity, float air_density, const glm::vec3& wind, float dt);
	static void setBodyEnabled(BodyID body, bool enabled);

	static void setBodyTransform(BodyID body, const glm::vec3& position, const glm::quat& rotation);
	static void setBodyLayers(BodyID body, LayerFilter layers);
	static auto setBodyLinearVelocity(BodyID body, const glm::vec3& velocity) -> bool;

	static void setShapeEnabled(ShapeID shape, bool enabled);
	void syncEnabledState();
	/// Teleports to a node pose, kinematic bodies also get the step velocity so they push what they hit
	void followNodeTransform(BodyID id, const glm::vec3& position, const glm::quat& rotation);

	[[nodiscard]]
	auto queryCandidates(BodyID ignored, const AABB& bounds, std::optional<LayerFilter> layers = std::nullopt) const
	    -> std::vector<ShapeID>;
	[[nodiscard]]
	auto layersOf(BodyID body) const -> std::optional<LayerFilter>;
	void collideCapsuleProbe(
	    const Body& probe_body, const Shape& probe_shape, std::span<const ShapeID> candidates, std::vector<QueryContact>& contacts
	) const;
	void collideSphereProbe(
	    const Body& probe_body, const Shape& probe_shape, std::span<const ShapeID> candidates, std::vector<QueryContact>& contacts
	) const;

	static void wakeBody(BodyID id);
	static void sleepBody(BodyID id);
	/// A lost contact wakes a sleeper only when the body leaving is moving or nothing else still holds it up
	void releaseSleeper(BodyID sleeper, BodyID other, const glm::vec3& normal_to_other);
	void wakeBodiesTouching(BodyID id);
	void wakeBodiesTouching(ShapeID id);
	void wakeJointPartners();
	void prepareJoints(float dt);
	void syncJointNodes();
	void checkJointAnchors();
	void breakOverloadedJoints(float dt);
	void syncLevitationExclusions();
	void breakJoint(JointID joint, JointBreakReason reason);
	void publishJoints();
	[[nodiscard]]
	auto findVoxelShape(BodyID body) const -> ShapeID;
	[[nodiscard]]
	auto voxelEndOf(BodyID body, const JointFrame& frame, const VoxelAnchorSettings& settings) const -> JointVoxelEnd;
	[[nodiscard]]
	auto countSolidAround(ShapeID shape, const glm::vec3& body_local, int radius_voxels) const -> std::optional<uint32_t>;
	void jointBodies(const Joint& joint, Body*& body_a, Body*& body_b);
	void addExclusion(BodyID a, BodyID b);
	void removeExclusion(BodyID a, BodyID b);
	void adjustJointContacts(std::vector<Manifold>& manifolds);
	void wakeBodiesInBounds(const AABB& bounds, bool exact = false);
	void convertImpulsesToDamage(std::span<const SimulationIsland> islands);
	void wakeDisturbedSleepers(float dt);
	void unlockDisturbedFragments();
	void markSupportedBodies();
	[[nodiscard]]
	auto isStill(const Body& body, float scale) const -> bool;
	[[nodiscard]]
	auto isStill(const Body& body, float scale, const glm::vec3& linear_velocity, const glm::vec3& angular_velocity) const -> bool;
	[[nodiscard]]
	auto sleepScale(size_t slot) const -> float;
	[[nodiscard]]
	auto sleeperIsHeldUp(BodyID id) const -> bool;
	void updateSleeping(float dt);
	[[nodiscard]]
	auto shouldSolve(const Manifold& manifold) const -> bool;
	[[nodiscard]]
	auto pairNeedsNarrowPhase(CollisionWorldView world, const BroadPhasePair& pair) const -> bool;

	[[nodiscard]]
	auto generateManifoldsAsync(CollisionWorldView world, std::span<const BroadPhasePair> candidates) -> std::vector<Manifold>;

	struct PersistentContacts {
		BroadPhasePair pair;
		uint32_t revision_a = 0;
		uint32_t revision_b = 0;
		uint64_t content_a = 0;
		uint64_t content_b = 0;
		glm::vec3 relative_position = {};
		glm::quat relative_rotation = {1.0f, 0.0f, 0.0f, 0.0f};
		float lever = 0.0f;
		std::vector<Manifold> manifolds;
		std::vector<std::array<glm::vec3, 4>> points_b;
		uint64_t found_tick = 0;
		uint64_t used_tick = 0;
	};

	auto reusePersistentContacts(CollisionWorldView world, const BroadPhasePair& pair, std::vector<Manifold>& out) -> bool;
	void storePersistentContacts(
	    CollisionWorldView world, std::span<const BroadPhasePair> searched, std::span<const Manifold> found
	);
	[[nodiscard]]
	auto persistentContactKey(CollisionWorldView world, const BroadPhasePair& pair) const -> std::optional<PersistentContacts>;

	[[nodiscard]]
	/// Returns m_constraints, valid until the next call
	auto prepareConstraints(const std::vector<Manifold>& manifolds) -> std::vector<Constraint>&;
	[[nodiscard]]
	auto prepareConstraint(const Manifold& manifold, const ContactPoint& contact) const -> std::optional<Constraint>;
	[[nodiscard]]
	/// Returns m_islands, valid until the next call
	auto buildIslands(std::span<const Manifold> manifolds, const std::vector<Constraint>& constraints)
	    -> std::vector<SimulationIsland>&;
	void updateCache(std::span<const Manifold> manifolds);

	struct BodyOwner {
		BodyID body;
		toast::Box<Rigidbody> rigidbody;
		toast::Box<toast::VoxelNode> voxel;
	};

	struct ContactNotice {
		toast::Box<Rigidbody> rigidbody;
		toast::Box<toast::VoxelNode> voxel;
		BodyID other_body;
		toast::Box<toast::Node> other_node;
		bool begin = false;
	};
	struct ContactNoticeBatch;

	[[nodiscard]]
	auto ownerOf(BodyID body) -> const BodyOwner*;
	void invalidateBodyOwners();
	void queueContactNotice(const BroadPhasePair& pair, bool begin);
	void flushContactNotices();
	static void deliverContactNotices(std::span<ContactNotice> notices);

	[[nodiscard]]
	auto findCachedContact(const BroadPhasePair& pair, uint8_t normal_index, ContactFeatureID feature_a, ContactFeatureID feature_b)
	    -> CachedContact*;
	[[nodiscard]]
	auto findCachedContact(
	    const BroadPhasePair& pair, uint8_t normal_index, ContactFeatureID feature_a, ContactFeatureID feature_b
	) const -> const CachedContact*;
	void warmStartConstraints(std::span<Constraint> constraints);
	void storeConstraintImpulses(std::span<const Constraint> constraints);
	[[nodiscard]]
	auto shapeRevision(ShapeID shape) const -> uint32_t;
	void incrementShapeRevision(ShapeID shape);
	void solveIslands(std::vector<SimulationIsland>& islands);
	void solveJointedIsland(
	    SimulationIsland& island, uint32_t substeps, float substep_dt, uint32_t substep_iterations, uint32_t position_iterations,
	    size_t& invalid_constraint_count
	);
	[[nodiscard]]
	auto solveConstraintBatch(std::span<Constraint> batch) -> size_t;
	[[nodiscard]]
	auto solveConstraint(Constraint& constraint) -> bool;
	void publishTransforms();
	[[nodiscard]]
	auto publishTransform(NodeBinding& binding) -> bool;
	[[nodiscard]]
	auto publishVoxelTransform(VoxelNodeBinding& binding) -> bool;
	[[nodiscard]]
	auto sleepingAndPublished(const VoxelNodeBinding& binding) const -> bool;

	[[nodiscard]]
	auto isQuiet() const -> bool;
	void publishVoxelRenderRecords();
	auto ownedVoxelShapes() -> std::span<const uint32_t>;
	void rebuildRenderPoseLookup();
	[[nodiscard]]
	auto renderDriverBody(const toast::Node& node) const -> BodyID;

	static auto velocityAtPoint(const Body& body, const glm::vec3& r) -> glm::vec3;
	static auto effectiveMassAlong(
	    const Body& body_a, const Body& body_b, const glm::vec3& r_a, const glm::vec3& r_b, const glm::vec3& direction
	) -> std::optional<float>;
	static auto angularMassAround(const Body& body_a, const Body& body_b, const glm::vec3& axis) -> float;
	static void applyImpulse(Body& body_a, Body& body_b, const glm::vec3& r_a, const glm::vec3& r_b, const glm::vec3& impulse);
	static void applyAngularImpulse(Body& body_a, Body& body_b, const glm::vec3& impulse);
	static auto solveNormal(Constraint& constraint, Body& body_a, Body& body_b) -> bool;
	static auto solveFriction(Constraint& constraint, Body& body_a, Body& body_b) -> bool;
	static auto solveRolling(Constraint& constraint, Body& body_a, Body& body_b) -> bool;
	[[nodiscard]]
	auto correctPositions(std::span<const size_t> manifold_indices) -> size_t;
	void publishProfile(std::span<const SimulationIsland> islands);
#if defined(TOAST_DEV_TOOLS)
	void captureDebugSnapshot(std::span<const SimulationIsland> islands);
	/// Island index per body slot, k_debug_no_island for bodies in none
	void fillBodyIslands(std::span<const SimulationIsland> islands, std::vector<uint32_t>& out) const;
#endif

	/// @param deferred_dirty when set only carves and collects the dirty bricks, finishSourceCarve does the rest once
	void clearFragmentFromSource(
	    ShapeID shape_id, VoxelShapeData& data, voxel::Volume& source, const DetachedComponent& component,
	    const RemovedVoxels* already_removed = nullptr, std::vector<glm::ivec3>* deferred_dirty = nullptr
	);

	/// Surface repair, bounds, mass and the small or empty leftovers of a source after one or more carves
	void finishSourceCarve(ShapeID shape_id, VoxelShapeData& data, voxel::Volume& source, std::span<const glm::ivec3> dirty_bricks);

	void emitDebris(
	    ShapeID shape_id, std::span<const DebrisVoxel> voxels, const DebrisBlast* blast, const FragmentPush* push, uint64_t seed,
	    bool together = false
	);

	void emitComponentDebris(ShapeID shape_id, const DetachedComponent& component, const FragmentPush* push);

	[[nodiscard]]
	auto spawnFragmentBody(
	    ShapeID source_shape_id, const DetachedComponent& component, const FragmentPush* push = nullptr,
	    std::vector<glm::ivec3>* deferred_dirty = nullptr
	) -> bool;
	auto smashShape(ShapeID shape_id, const SmashVolume& volume, const CapsuleSmash& smash, bool chunks) -> uint32_t;
	auto explodeShape(ShapeID shape_id, const ExplosionDamage& explosion) -> uint32_t;
	[[nodiscard]]
	auto explosionPush(ShapeID shape_id, const DetachedComponent& piece, const ExplosionDamage& explosion)
	    -> std::optional<FragmentPush>;
	auto breakPieces(
	    ShapeID shape_id, SmashPieces& picked, bool chunks,
	    const std::function<std::optional<FragmentPush>(const DetachedComponent&)>& push_for, const AABB& wake_bounds,
	    uint32_t max_spawns = 0
	) -> uint32_t;
	[[nodiscard]]
	auto marchVoxelRay(const glm::vec3& origin, const glm::vec3& direction, float max_distance) -> std::optional<VoxelRayHit>;
	[[nodiscard]]
	auto spawnStaticSplitBody(ShapeID source_shape_id, const DetachedComponent& component) -> bool;
	void despawnSettledFragments(float dt);
	void destroyFallenBodies();
	void retireVoxelBody(BodyID id);
	auto debrisIfSmall(ShapeID shape) -> bool;
	void destroyFragmentsOf(BodyID origin);
	void destroyAllFragments();

	[[nodiscard]]
	auto voxelNodeFor(ShapeID shape) -> toast::VoxelNode*;

	[[nodiscard]]
	static auto partOf(const VoxelNodeBinding& binding) -> toast::VoxelPart*;

	void recordVoxelDamage(ShapeID shape, uint32_t count, glm::vec3 index_sum);
	void noteVoxelShapeEmptied(ShapeID shape);

	void reapFragments();
	void destroyFragmentRecord(BodyID id);
	void queuePendingFragments(std::span<const ConnectivityResult> results);
	void spawnBudgetedFragments();
	[[nodiscard]]
	auto reconcileComponent(const voxel::Volume& volume, const DetachedComponent& component) const -> bool;
	void enforceFragmentBudget(float dt);
	void fadeFragmentGlow(float dt);
	void unlockSleep(BodyID id);
	void recheckNeighborsOf(BodyID id);
	void rebuildFragmentIndex();
	void refreshPalette(uint64_t palette_uid);
	void refreshAllPalettes();
	auto createVoxelShapeInternal(
	    BodyID owner, const VoxelShape& shape, voxel::Volume* external, std::unique_ptr<voxel::Volume>& owned,
	    const voxel::Palette& palette, const voxel::MaterialLibrary& materials, const voxel::MassMoments* known_moments = nullptr
	) -> ShapeID;

	void checkTriggers();
	void overlapShape(
	    BodyID ignored, LayerFilter layers, const Shape& probe, const glm::vec3& position, const glm::quat& rotation,
	    std::vector<BodyID>& bodies
	) const;

	inline static Simulator* instance = nullptr;
	inline static std::atomic<std::shared_ptr<const QuerySnapshot>> published_query_snapshot;

	TOAST_LOCKABLE(std::mutex, m_wind_mutex, "Physics wind");
	std::optional<glm::vec3> m_level_wind;

	mutable std::thread::id m_owner_thread;
	std::atomic<SimulationPhase> m_phase = SimulationPhase::idle;
	NarrowPhase m_narrow_phase;

	std::vector<BodySlot> m_bodies;
	std::deque<uint32_t> m_free_body_slots;

	std::vector<JointSlot> m_joints;
	std::deque<uint32_t> m_free_joint_slots;
	size_t m_joint_count = 0;
	std::vector<_detail::JointRow> m_joint_rows;
	std::vector<uint8_t> m_joint_active;
	std::vector<uint32_t> m_joint_next_free_batch;
	std::vector<uint32_t> m_joint_wave;
	std::vector<uint8_t> m_joint_substepped;
	std::vector<uint8_t> m_joint_hovering;
	std::vector<uint64_t> m_excluded_pairs;
	Body m_world_body {.type = BodyType::static_body, .inverse_mass = 0.0f};

	struct JointBinding {
		JointID joint;
		toast::Box<Joint3D> node;
		bool broken = false;
	};

	struct BrokenJoint {
		JointID joint;
		JointBreakReason reason = JointBreakReason::requested;
	};

	std::vector<JointBinding> m_joint_bindings;
	std::vector<BrokenJoint> m_broken_joints;
	std::vector<NodeBinding> m_node_bindings;
	std::vector<VoxelNodeBinding> m_voxel_bindings;
	bool m_body_owners_dirty = true;
	std::vector<BodyOwner> m_body_owners;
	std::vector<ContactNotice> m_contact_notices;
	std::vector<toast::VoxelNode*> m_mass_dirty_nodes;

	/// Persistent wake/sleep scratch sized to m_bodies each tick instead of reallocated
	std::vector<uint8_t> m_body_supported;
	std::vector<uint8_t> m_sleep_ready;
	std::vector<uint8_t> m_sleep_moving;
	std::vector<uint8_t> m_sleep_blocked;
	/// A cached contact with something below holds the body up
	std::vector<uint8_t> m_contact_supported;
	/// Overlap already removed from a body this pass so stacked manifolds stop pushing the same overlap twice
	std::vector<glm::vec3> m_position_shift;

	/// Persistent buildIslands scratch reused across ticks and across islands instead of reallocated
	std::vector<size_t> m_island_parents;
	std::vector<bool> m_island_participates;
	std::vector<size_t> m_island_by_root;
	std::vector<uint64_t> m_island_color_mask;
	std::vector<uint32_t> m_island_next_free_batch;
	std::vector<uint32_t> m_island_constraint_batch;
	std::vector<size_t> m_island_batch_cursor;
	std::vector<Constraint> m_island_reordered_scratch;
	/// prepareConstraints storage kept across ticks, one chunk vector and reject count per job
	std::vector<const Manifold*> m_prepare_active_manifolds;
	std::vector<std::vector<Constraint>> m_prepare_chunks;
	std::vector<size_t> m_prepare_chunk_rejected;
	std::vector<Constraint> m_constraints;
	/// Islands of the last tick, spares keep the capacity of their vectors for the next one
	std::vector<SimulationIsland> m_islands;
	std::vector<SimulationIsland> m_island_spares;

	/// Reused across waves instead of a fresh vector every iteration x wave x tick
	std::vector<size_t> m_wave_chunk_invalid_counts;
	std::vector<glm::vec3> m_joint_predicted_center;
	std::vector<size_t> m_jointed_invalid_counts;
	std::vector<size_t> m_jointed_order;
	std::vector<std::vector<size_t>> m_jointed_jobs;

	std::vector<ShapeSlot> m_shapes;
	std::deque<uint32_t> m_free_shape_slots;

	BroadPhase m_broad_phase;
	std::vector<Manifold> m_manifolds;
	std::vector<CachedManifold> m_cached_manifolds;
	/// Swapped with m_cached_manifolds every updateCache so neither side reallocates
	std::vector<CachedManifold> m_cached_manifolds_next;
	std::unordered_map<uint64_t, PersistentContacts> m_persistent_contacts;
	mutable PhysicsStepProfile m_profile;
	PhysicsStepProfile m_published_profile;
#if defined(TOAST_DEV_TOOLS)
	std::mutex m_debug_mutex;
	PhysicsDebugSnapshot m_debug_snapshot;
	PhysicsDebugSnapshot m_debug_scratch;
	std::vector<DebugTickSample> m_debug_history;
	size_t m_debug_history_head = 0;
	/// Wall time per island index, only jointed islands are timed
	std::vector<float> m_debug_island_ms;
	/// slot << 32 | generation, all ones for none
	std::atomic<uint64_t> m_debug_selected_island {std::numeric_limits<uint64_t>::max()};
	std::atomic<uint64_t> m_debug_selected_body {std::numeric_limits<uint64_t>::max()};
	bool m_debug_captured = false;
#endif

	std::vector<VoxelShapeSlot> m_voxel_shapes;
	std::deque<uint32_t> m_free_voxel_shape_slots;
	std::vector<VoxelRenderRecord> m_voxel_render_records;
	std::vector<DebrisSpawn> m_debris_spawns;
	std::vector<DebrisPush> m_debris_pushes;

	TOAST_LOCKABLE(std::mutex, m_damage_mutex, "Physics damage");
	std::vector<DamageCommand> m_damage_commands;
	bool m_connectivity_scan_needed = true;
	std::vector<DebugDirtyBrick> m_debug_dirty_bricks;

	uint64_t m_next_fragment_sequence = 1;
	uint64_t m_tick_index = 0;
	void publishQuerySnapshot();
	/// Unpublished snapshot nobody reads anymore so its buffers get refilled instead of reallocated
	std::shared_ptr<QuerySnapshot> m_spare_query_snapshot;
	/// Steps only mark it so a burst of fixed steps copies once per frame
	std::atomic<bool> m_query_snapshot_dirty = false;
	/// Palette reloads change voxel copies without bumping any revision
	bool m_query_voxels_stale = false;
	std::vector<FragmentRecord> m_fragments;
	std::unordered_map<uint32_t, size_t> m_fragment_index;
	std::vector<PendingFragments> m_pending_fragments;
	std::vector<BodyID> m_doomed_fragments;
	std::vector<BodyID> m_scheduled_kills;

	/// Round robin start so a connectivity job cap does not starve the same shapes
	size_t m_connectivity_cursor = 0;

	float m_interpolation_alpha = 0.0f;

	std::vector<std::pair<const toast::Node*, BodyID>> m_render_pose_drivers;
	std::vector<uint32_t> m_integrate_work;
	std::vector<uint32_t> m_tunneling_shape_of_body;
	std::vector<ShapeID> m_split_shapes;
	std::vector<uint32_t> m_owned_shape_slots;
	event::Listener m_listener;

	// triggers stuff
	std::vector<toast::Box<Trigger>> m_triggers;
};

}

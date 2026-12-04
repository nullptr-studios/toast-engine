#include "simulator.hpp"

#include "accumulator.hpp"
#include "anchor_mask.hpp"
#include "contact_events.hpp"
#include "fracture.hpp"
#include "fragment_extraction.hpp"
#include "nodes/box_collider.hpp"
#include "nodes/capsule_collider.hpp"
#include "nodes/collider.hpp"
#include "nodes/dynamic_rigidbody.hpp"
#include "nodes/kinematic_rigidbody.hpp"
#include "nodes/rigidbody.hpp"
#include "nodes/sphere_collider.hpp"
#include "nodes/trigger.hpp"
#include "physics_settings.hpp"
#include "query_snapshot.hpp"
#include "shatter.hpp"
#include "toast/physics/body.hpp"
#include "voxel_data_lock.hpp"
#include "voxel_smash.hpp"

#include <bit>
#include <deque>
#include <numeric>
#include <thread>
#include <toast/voxel/assets/voxel_model.hpp>
#include <toast/voxel/mass_accumulator.hpp>
#include <toast/voxel/nodes/voxel_node.hpp>
#include <toast/voxel/voxel_edit.hpp>
#include <toast/world/world_events.hpp>

namespace physics {

struct Simulator::ContactNoticeBatch : event::Event<ContactNoticeBatch> {
	explicit ContactNoticeBatch(std::vector<ContactNotice>&& batch) : notices(std::move(batch)) { }

	std::vector<ContactNotice> notices;
};

namespace {
constexpr float unit_scale_tolerance = 1.0e-3f;
constexpr float k_voxel_half_diagonal = 0.8660254f * voxel::k_voxel_size;

struct CachedManifoldKey {
	const BroadPhasePair& pair;
	uint8_t normal_index;
};

[[nodiscard]]
auto cachedManifoldLess(const CachedManifold& manifold, CachedManifoldKey key) -> bool {
	return manifold.pair < key.pair || (manifold.pair == key.pair && manifold.normal_index < key.normal_index);
}

[[nodiscard]]
auto cachedManifoldLess(const CachedManifold& lhs, const CachedManifold& rhs) -> bool {
	return cachedManifoldLess(lhs, CachedManifoldKey {.pair = rhs.pair, .normal_index = rhs.normal_index});
}

[[nodiscard]]
auto cachedManifoldMatches(const CachedManifold& manifold, CachedManifoldKey key) -> bool {
	return manifold.pair == key.pair && manifold.normal_index == key.normal_index;
}

[[nodiscard]]
auto sameBodyPair(const Constraint& lhs, const Constraint& rhs) -> bool {
	return lhs.body_a == rhs.body_a && lhs.body_b == rhs.body_b;
}

/// One thread pool job share of a constraint wave may hold pieces of more than one island batch
struct ConstraintChunk {
	std::vector<std::span<Constraint>> pieces;
};

/// Splits a wave per island spans into at most job_count roughly equal chunks cutting across islands freely
auto chunkConstraintWave(std::span<const std::span<Constraint>> spans, size_t job_count) -> std::vector<ConstraintChunk> {
	size_t total = 0;
	for (const std::span<Constraint>& span : spans) {
		total += span.size();
	}
	if (total == 0 || job_count == 0) {
		return {};
	}
	job_count = std::min(job_count, total);
	const size_t target = (total + job_count - 1) / job_count;

	std::vector<ConstraintChunk> chunks;
	chunks.reserve(job_count);
	ConstraintChunk current;
	size_t current_size = 0;
	for (const std::span<Constraint>& span : spans) {
		size_t offset = 0;
		while (offset < span.size()) {
			if (current_size >= target) {
				chunks.push_back(std::move(current));
				current = ConstraintChunk {};
				current_size = 0;
			}
			size_t end = std::min(span.size(), offset + (target - current_size));
			while (end < span.size() && sameBodyPair(span[end - 1], span[end])) {
				++end;
			}
			current.pieces.push_back(span.subspan(offset, end - offset));
			current_size += end - offset;
			offset = end;
		}
	}
	if (!current.pieces.empty()) {
		chunks.push_back(std::move(current));
	}
	return chunks;
}

// TODO: do this but with materials
[[nodiscard]]
auto placeholderMaterialLibrary() -> const voxel::MaterialLibrary& {
	static const voxel::MaterialLibrary library = [] {
		voxel::MaterialLibrary lib;
		lib.materials.assign(voxel::k_max_physical_materials, voxel::PhysicalMaterial {});
		return lib;
	}();
	return library;
}

[[nodiscard]]
auto computeOccupiedBounds(const voxel::Volume& volume) -> AABB {
	ZoneScopedN("physics::ComputeOccupiedBounds");

	const std::optional<voxel::EditBounds> bounds = voxel::occupiedBounds(volume);
	if (not bounds.has_value()) {
		// nothing left
		return {};
	}
	return {
	  .min = glm::vec3(bounds->min) * voxel::k_voxel_size,
	  .max = glm::vec3(bounds->max + glm::ivec3(1)) * voxel::k_voxel_size,
	};
}

[[nodiscard]]
auto accumulateMassMoments(const voxel::Volume& volume, const voxel::Palette& palette, const voxel::MaterialLibrary& materials)
    -> voxel::MassMoments {
	ZoneScopedN("physics::AccumulateMassMoments");

	voxel::MassMoments moments;
	const DensityTable density = voxel::densityTable(palette, materials);
	const auto brick_dim = static_cast<int32_t>(voxel::k_brick_dim);
	volume.forEachSolidBrick([&](glm::ivec3 brick, uint32_t) {
		moments += maskedMoments(volume, volume.entryAt(brick), *volume.occupancyPointer(brick), true, brick * brick_dim, density);
	});
	return moments;
}
}

Simulator::PhaseScope::PhaseScope(Simulator& simulator, SimulationPhase expected, SimulationPhase next)
    : m_simulator(simulator),
      m_previous(expected),
      m_active(next) {
	const SimulationPhase current = m_simulator.m_phase.load(std::memory_order_relaxed);
	TOAST_ASSERT(current == expected, "Physics", "Invalid physics simulation phase transition");
	m_previous = current;
	m_simulator.m_phase.store(next, std::memory_order_relaxed);
}

namespace {

std::atomic<std::thread::id> g_simulator_thread {};    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

struct Requests {
	TOAST_LOCKABLE(std::mutex, mutex, "Physics requests");
	std::deque<std::move_only_function<void()>> queue;
	std::atomic<size_t> pending {0};    ///< queued, plus the one being carried out
	bool running = false;               ///< only the simulator thread touches it
};

auto requests() -> Requests& {
	static auto& value = *new Requests();    // NOLINT(cppcoreguidelines-owning-memory)
	return value;
}
}

Simulator::PhaseScope::~PhaseScope() {
	TOAST_ASSERT(
	    m_simulator.m_phase.load(std::memory_order_relaxed) == m_active,
	    "Physics",
	    "Physics simulation phase changed while a phase scope was active"
	);
	m_simulator.m_phase.store(m_previous, std::memory_order_relaxed);
}

Simulator::Simulator() {
	TOAST_ASSERT(not instance, "Physics", "Simulator can only be created once");
	TOAST_INFO("Physics", "Simulator created");
	instance = this;
	published_query_snapshot.store(std::make_shared<const QuerySnapshot>(), std::memory_order_release);

	m_listener.subscribe<event::VoxelPaletteAssetReloaded>([this](event::VoxelPaletteAssetReloaded& e) {
		refreshPalette(e.uid.data());
	});
	// Palettes copy materials into the shapes so editing a material asset has to refresh them
	m_listener.subscribe<event::DataAssetReloaded>([this](event::DataAssetReloaded& e) {
		const std::string type = assets::typeOf(e.uid);
		if (type == "physics_material" || type == "destruction_material") {
			refreshAllPalettes();
		}
	});
	// A new level starts with the settings wind
	m_listener.subscribe<event::SetWorldRoot>([](event::SetWorldRoot&) { resetWind(); }, 10);
	m_listener.subscribe<ContactNoticeBatch>([](ContactNoticeBatch& batch) { deliverContactNotices(batch.notices); });
}

void Simulator::setWind(const glm::vec3& wind) {
	if (not instance) {
		return;
	}
	if (not std::isfinite(wind.x) || not std::isfinite(wind.y) || not std::isfinite(wind.z)) {
		TOAST_WARN("Physics", "Ignored a non-finite wind");
		return;
	}
	std::scoped_lock lock(instance->m_wind_mutex);
	instance->m_level_wind = wind;
}

auto Simulator::wind() -> glm::vec3 {
	if (not instance) {
		return tunables().wind;
	}
	std::scoped_lock lock(instance->m_wind_mutex);
	return instance->m_level_wind.value_or(tunables().wind);
}

void Simulator::resetWind() {
	if (not instance) {
		return;
	}
	std::scoped_lock lock(instance->m_wind_mutex);
	instance->m_level_wind.reset();
}

void Simulator::clearUnownedBodies() {
	if (instance != nullptr) {
		if (not onSimulatorThread()) {
			request([] { clearUnownedBodies(); });
			return;
		}
		// Node unregistrations queued by the scene teardown go first so their bodies are already gone
		runPendingRequests();
		if (not instance->mainThreadMutationAllowed()) {
			return;
		}
		if (not instance->m_fragments.empty() || not instance->m_split_shapes.empty()) {
			TOAST_INFO(
			    "Physics",
			    "Clearing {} fragments and {} static splits for a scene change",
			    instance->m_fragments.size(),
			    instance->m_split_shapes.size()
			);
		}
		instance->destroyAllFragments();
	}
	clearDebris();
}

Simulator::~Simulator() {
	TOAST_INFO("Physics", "Simulator destroyed");
	published_query_snapshot.store(nullptr, std::memory_order_release);
	clearDebris();
	instance = nullptr;
	// Finish all requests before destroying
	Requests& all = requests();
	std::scoped_lock lock(all.mutex);
	all.queue.clear();
	all.pending.store(0, std::memory_order_release);
}

auto Simulator::querySnapshot() -> std::shared_ptr<const QuerySnapshot> {
	// A physics tick between steps reads the step before it, only the tick thread is serial with the simulation
	if (instance != nullptr && instance->m_query_snapshot_dirty.load(std::memory_order_acquire) && onSimulatorThread() &&
	    instance->m_phase.load(std::memory_order_relaxed) == SimulationPhase::idle) {
		instance->publishQuerySnapshot();
	}
	return published_query_snapshot.load(std::memory_order_acquire);
}

void Simulator::publishQuerySnapshot() {
	ZoneScopedN("physics::PublishQuerySnapshot");
	m_query_snapshot_dirty.store(false, std::memory_order_relaxed);
	std::shared_ptr<const QuerySnapshot> previous = published_query_snapshot.load(std::memory_order_acquire);
	std::shared_ptr<QuerySnapshot> snapshot = std::exchange(m_spare_query_snapshot, nullptr);
	if (not snapshot) {
		snapshot = std::make_shared<QuerySnapshot>();
	}
	// Copy assignment keeps the spare capacity
	snapshot->tree = m_broad_phase.tree();
	snapshot->bodies = m_bodies;
	snapshot->shapes = m_shapes;
	snapshot->fat_margin = tunables().broadphase_fat_margin;
	snapshot->tick = m_tick_index;
	{
		std::scoped_lock voxel_lock {voxelDataMutex()};
		const std::vector<QueryVoxel>* cached = previous && not m_query_voxels_stale ? &previous->voxels : nullptr;
		m_query_voxels_stale = false;
		snapshot->voxels.resize(m_voxel_shapes.size());
		for (size_t index = 0; index < m_voxel_shapes.size(); ++index) {
			const VoxelShapeSlot& source = m_voxel_shapes[index];
			const voxel::Volume* volume = source.data ? source.data->volume : nullptr;
			QueryVoxel key {
			  .generation = source.generation,
			  .volume_id = volume ? volume->id() : 0,
			  .volume_revision = volume ? volume->revision() : 0,
			  .surface_revision = source.data ? source.data->surface_revision : 0,
			};
			if (cached != nullptr && index < cached->size()) {
				const QueryVoxel& hit = (*cached)[index];
				if ((hit.data != nullptr) == source.data.has_value() && hit.generation == key.generation &&
				    hit.volume_id == key.volume_id && hit.volume_revision == key.volume_revision &&
				    hit.surface_revision == key.surface_revision) {
					snapshot->voxels[index] = hit;
					continue;
				}
			}
			if (source.data) {
				std::shared_ptr<const VoxelShapeData>& recycled = snapshot->voxels[index].data;
				std::shared_ptr<VoxelShapeData> data = recycled.use_count() == 1
				                                           ? std::const_pointer_cast<VoxelShapeData>(std::move(recycled))
				                                           : std::make_shared<VoxelShapeData>();
				data->surface = source.data->surface;
				data->palette = source.data->palette;
				data->materials = source.data->materials;
				if (volume == nullptr) {
					data->owned_volume.reset();
				} else if (data->owned_volume) {
					data->owned_volume->reshareFrom(*volume);
				} else {
					data->owned_volume = std::make_unique<voxel::Volume>(voxel::Volume::instanceOf(*volume));
				}
				data->volume = data->owned_volume.get();
				key.data = std::move(data);
			}
			snapshot->voxels[index] = std::move(key);
		}
	}
	uint64_t fingerprint = 0xcbf29ce484222325ull ^ (static_cast<uint64_t>(m_bodies.size()) << 32) ^ m_shapes.size();
	const auto mix = [&fingerprint](uint64_t value) {
		fingerprint = (fingerprint ^ value) * 0x100000001b3ull;
		fingerprint ^= fingerprint >> 29;
	};
	const auto node_key = [](const auto& node) -> uint64_t {
		return node.exists() ? reinterpret_cast<uint64_t>(&*node) : 0;    // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
	};
	for (const NodeBinding& binding : m_node_bindings) {
		mix((static_cast<uint64_t>(binding.body.slot) << 32) | binding.body.generation);
		mix(node_key(binding.node));
		for (const ColliderBinding& collider : binding.colliders) {
			mix((static_cast<uint64_t>(collider.shape.slot) << 32) | collider.shape.generation);
			mix(node_key(collider.node));
		}
	}
	for (const VoxelNodeBinding& binding : m_voxel_bindings) {
		mix((static_cast<uint64_t>(binding.body.slot) << 32) | binding.body.generation);
		mix((static_cast<uint64_t>(binding.shape.slot) << 32) | binding.shape.generation);
		mix(node_key(binding.node));
	}
	if (snapshot->bindings_fingerprint != fingerprint || snapshot->body_nodes.size() != m_bodies.size() ||
	    snapshot->collider_nodes.size() != m_shapes.size()) {
		snapshot->bindings_fingerprint = fingerprint;
		snapshot->collider_nodes.assign(m_shapes.size(), {});
		snapshot->body_nodes.assign(m_bodies.size(), {});
		for (const NodeBinding& binding : m_node_bindings) {
			if (binding.body.slot < snapshot->body_nodes.size()) {
				snapshot->body_nodes[binding.body.slot] = binding.node;
			}
			for (const ColliderBinding& collider : binding.colliders) {
				if (collider.shape.slot < snapshot->collider_nodes.size()) {
					snapshot->collider_nodes[collider.shape.slot] = collider.node;
				}
			}
		}
		for (const VoxelNodeBinding& binding : m_voxel_bindings) {
			if (binding.body.slot < snapshot->body_nodes.size()) {
				snapshot->body_nodes[binding.body.slot] = binding.node;
			}
			if (binding.shape.slot < snapshot->collider_nodes.size()) {
				snapshot->collider_nodes[binding.shape.slot] = binding.node;
			}
		}
	}
	published_query_snapshot.store(std::move(snapshot), std::memory_order_release);
	// Readers only reach it through the published pointer so one owner left means nobody reads it
	if (previous.use_count() == 1) {
		m_spare_query_snapshot = std::const_pointer_cast<QuerySnapshot>(std::move(previous));
	}
}

void Simulator::registerRigidbody(Rigidbody& node) {
	ZoneScopedN("physics::RegisterRigidbody");

	TOAST_ASSERT(instance, "Physics", "Simulator instance is null; cannot register rigidbody");
	if (not onSimulatorThread()) {
		request([box = node.box().as<Rigidbody>()]() mutable {
			if (box.exists()) {
				registerRigidbody(*box);
			}
		});
		return;
	}
	runPendingRequests();
	if (not instance->mainThreadMutationAllowed()) {
		return;
	}
	if (instance->valid(node.m_body)) {
		return;
	}

	PhysicsMaterial material;
	if (node.material.hasValue()) {
		material.restitution = node.material->restitution();
		material.static_friction = node.material->staticFriction();
		material.dynamic_friction = node.material->dynamicFriction();
		material.rolling_friction = node.material->rollingFriction();
		material.spin_friction = node.material->spinFriction();
	}

	BodyDescriptor body_descriptor = node.descriptor();
	body_descriptor.start_asleep = true;
	const BodyID body = instance->createBody(body_descriptor);
	node.assignBody(body);
	if (instance->valid(body)) {
		setBodyEnabled(body, node.enabled());
		NodeBinding binding {.body = body, .node = node.box().as<Rigidbody>(), .dynamic = node.box().as<DynamicRigidbody>()};

		size_t registered_shape_count = 0;
		for (const auto& child : node.children()) {
			ShapeID shape;
			toast::Box<Collider> collider;

			if (const auto sphere = child.as<SphereCollider>(); sphere.exists()) {
				shape = instance->createSphere(body, SphereShape {.local_center = sphere->position, .radius = sphere->radius}, material);
				collider = sphere;
			} else if (const auto box = child.as<BoxCollider>(); box.exists()) {
				shape = instance->createBox(
				    body, BoxShape {.local_center = box->position, .local_rotation = box->rotation, .size = box->size}, material
				);
				collider = box;
			} else if (const auto capsule = child.as<CapsuleCollider>(); capsule.exists()) {
				shape = instance->createCapsule(
				    body,
				    CapsuleShape {
				      .local_center = capsule->position,
				      .local_rotation = capsule->rotation,
				      .radius = capsule->radius,
				      .height = capsule->height,
				    },
				    material
				);
				collider = capsule;
			} else {
				continue;
			}

			if (not instance->valid(shape)) {
				TOAST_WARN("Physics", "Invalid collider on rigidbody '{}' was not registered", node.name());
				continue;
			}

			collider->assignShape(shape);
			setShapeEnabled(shape, node.enabled() && collider->enabled() && not collider->disabled);
			binding.colliders.push_back({.shape = shape, .node = std::move(collider)});
			wakeBody(body);
			++registered_shape_count;
		}

		instance->m_node_bindings.emplace_back(std::move(binding));
		instance->invalidateBodyOwners();

		if (registered_shape_count == 0) {
			TOAST_WARN("Physics", "Rigidbody '{}' registered without an enabled valid collider", node.name());
		} else {
			// All shapes exist now so we can calculate their inertia
			instance->rebuildMassProperties(body);
			TOAST_TRACE("Physics", "Registered rigidbody '{}' with {} shapes", node.name(), registered_shape_count);
		}
	}
}

void Simulator::unregisterRigidbody(Rigidbody& node) {
	ZoneScopedN("physics::UnregisterRigidbody");

	if (!instance) {
		return;
	}
	if (not onSimulatorThread()) {
		request([box = node.box().as<Rigidbody>()]() mutable {
			if (box.exists()) {
				unregisterRigidbody(*box);
			} else if (instance) {
				instance->dropRigidbodyBinding(box);    // the node is gone by now but the body is not
			}
		});
		return;
	}
	runPendingRequests();
	if (not instance->mainThreadMutationAllowed()) {
		return;
	}
	const BodyID body = node.m_body;
	if (instance->valid(body)) {
		TOAST_TRACE("Physics", "Unregistering rigidbody '{}'", node.name());
	}
	for (NodeBinding& binding : instance->m_node_bindings) {
		if (binding.body != body) {
			continue;
		}
		for (ColliderBinding& collider : binding.colliders) {
			if (collider.node.exists()) {
				collider.node->assignShape({});
			}
		}
	}
	instance->destroyBody(body);
	std::erase_if(instance->m_node_bindings, [body](const NodeBinding& binding) { return binding.body == body; });
	instance->invalidateBodyOwners();
	node.assignBody({});
}

namespace {

[[nodiscard]]
inline auto isMovingKinematic(const Body& body) noexcept -> bool {
	return glm::dot(body.linear_velocity, body.linear_velocity) > 0.0f ||
	       glm::dot(body.angular_velocity, body.angular_velocity) > 0.0f;
}

[[nodiscard]]
constexpr auto bodyTypeOf(toast::SimulationType type) noexcept -> BodyType {
	switch (type) {
		case toast::SimulationType::static_body: return BodyType::static_body;
		case toast::SimulationType::kinematic: return BodyType::kinematic_body;
		case toast::SimulationType::dynamic: return BodyType::dynamic_body;
	}
	return BodyType::dynamic_body;
}

}

void Simulator::registerVoxelNode(toast::VoxelNode& node) {
	ZoneScopedN("physics::RegisterVoxelNode");
	if (not instance) {
		return;
	}
	if (not onSimulatorThread()) {
		request([box = node.box().as<toast::VoxelNode>()]() mutable {
			if (box.exists()) {
				registerVoxelNode(*box);
			}
		});
		return;
	}
	runPendingRequests();
	if (not instance->mainThreadMutationAllowed()) {
		return;
	}
	if (std::ranges::any_of(instance->m_voxel_bindings, [&node](const VoxelNodeBinding& binding) {
		    return binding.node.exists() && &*binding.node == &node;
	    })) {
		return;
	}

	PhysicsMaterial material;

	node.syncWorldTransform();
	const BodyType body_type = bodyTypeOf(node.simulation_type);
	const bool dynamic_body = body_type == BodyType::dynamic_body;

	const auto add_body = [&](toast::VoxelPart* part) {
		const BodyID body = instance->createBody(
		    BodyDescriptor {
		      .type = body_type,
		      .allow_sleep = node.allow_sleep,
		      .start_asleep = true,
		      .position = node.world_position,
		      .rotation = node.world_rotation,
		      .linear_velocity = body_type == BodyType::kinematic_body && part == nullptr ? node.linear_velocity : glm::vec3 {0.0f},
		      .angular_velocity = body_type == BodyType::kinematic_body && part == nullptr ? node.angular_velocity : glm::vec3 {0.0f},
		      .mass = 1.0f, // calculated later
		      .gravity_scale = node.gravity_scale,
		      .linear_damping = node.linear_damping,
		      .angular_damping = node.angular_damping,
		      .drag_scale = node.drag_scale,
		      .layers = {.included = node.included, .excluded = node.excluded},
		}
		);
		if (not instance->valid(body)) {
			return;
		}

		const ShapeID shape = instance->createVoxelShape(body, node, part);
		if (not instance->valid(shape)) {
			instance->destroyBody(body);
			return;
		}
		if (Shape* stored_shape = instance->tryGetShape(shape)) {
			stored_shape->material = material;
		}

		if (part != nullptr) {
			part->body = body;
			part->shape = shape;
			part->has_pose = false;
		} else {
			node.assignBody(body);
			node.assignShape(shape);
		}
		setBodyEnabled(body, node.enabled());
		setShapeEnabled(shape, node.enabled());
		instance->m_voxel_bindings.push_back({
		  .body = body,
		  .shape = shape,
		  .node = node.box().as<toast::VoxelNode>(),
		  .is_part = part != nullptr,
		  .fixed_body = body_type == BodyType::static_body,
		  .source_revision = part != nullptr ? part->revision : node.revision(),
		  .part_key = part != nullptr ? part->key : 0,
		  .source_model = node.getModel().uid().data(),
		  .source_palette = node.paletteUid(),
		});
		instance->invalidateBodyOwners();

		if (dynamic_body) {
			instance->rebuildMassProperties(body);
		}
	};

	if (node.usesParts()) {
		// Every part is its own body
		// They won't fall apart unless they are dynamic so it's fine (mostly) (i think)
		for (toast::VoxelPart& part : node.m_parts) {
			if (part.volume != nullptr) {
				add_body(&part);
			}
		}
	} else {
		add_body(nullptr);
	}
}

void Simulator::unregisterVoxelNode(toast::VoxelNode& node) {
	ZoneScopedN("physics::UnregisterVoxelNode");
	if (not instance) {
		return;
	}
	if (not onSimulatorThread()) {
		request([box = node.box().as<toast::VoxelNode>()]() mutable {
			if (box.exists()) {
				unregisterVoxelNode(*box);
			} else if (instance) {
				instance->dropVoxelBinding(box);
			}
		});
		return;
	}
	runPendingRequests();
	if (not instance->mainThreadMutationAllowed()) {
		return;
	}

	for (const VoxelNodeBinding& binding : instance->m_voxel_bindings) {
		if (binding.node.exists() && &*binding.node == &node) {
			instance->destroyFragmentsOf(binding.body);
			instance->destroyBody(binding.body);
		}
	}
	std::erase_if(instance->m_voxel_bindings, [&node](const VoxelNodeBinding& binding) {
		return binding.node.exists() && &*binding.node == &node;
	});
	instance->invalidateBodyOwners();
	node.assignBody({});
	node.assignShape({});

	std::scoped_lock voxel_lock {voxelDataMutex()};
	node.m_retired_volumes.clear();
	for (toast::VoxelPart& part : node.m_parts) {
		part.body = {};
		part.shape = {};
		part.has_pose = false;
		part.retired.clear();
	}
}

void Simulator::registerTrigger(Trigger& node) {
	ZoneScoped;
	TOAST_ASSERT(instance, "Physics", "Tried to register a trigger without a physics system");

	if (not onSimulatorThread()) {
		request([box = node.box().as<Trigger>()]() mutable {
			if (box.exists()) {
				registerTrigger(*box);
			}
		});
		return;
	}
	runPendingRequests();
	if (not instance->mainThreadMutationAllowed()) {
		return;
	}

	const auto trigger = node.box().as<Trigger>();
	if (std::ranges::find(instance->m_triggers, trigger) == instance->m_triggers.end()) {
		instance->m_triggers.emplace_back(trigger);
	}
}

void Simulator::unregisterTrigger(Trigger& node) {
	ZoneScoped;
	if (not instance) {
		return;
	}

	if (not onSimulatorThread()) {
		request([box = node.box().as<Trigger>()]() mutable {
			if (instance) {
				std::erase(instance->m_triggers, box);
			}
		});
		return;
	}
	runPendingRequests();
	if (not instance->mainThreadMutationAllowed()) {
		return;
	}

	std::erase(instance->m_triggers, node.box().as<Trigger>());
}

auto Simulator::nodeFor(BodyID body) -> toast::Box<toast::Node> {
	if (not instance) {
		return {};
	}

	if (onSimulatorThread() && instance->m_phase.load(std::memory_order_relaxed) != SimulationPhase::worker_execution) {
		const BodyOwner* owner = instance->ownerOf(body);
		if (owner == nullptr) {
			return {};
		}
		return owner->rigidbody.exists() ? toast::Box<toast::Node>(owner->rigidbody) : toast::Box<toast::Node>(owner->voxel);
	}

	const auto rigidbody_binding =
	    std::ranges::find_if(instance->m_node_bindings, [body](const NodeBinding& candidate) { return candidate.body == body; });
	if (rigidbody_binding != instance->m_node_bindings.end()) {
		return rigidbody_binding->node;
	}

	const auto voxel_binding = std::ranges::find_if(instance->m_voxel_bindings, [body](const VoxelNodeBinding& candidate) {
		return candidate.body == body;
	});
	if (voxel_binding != instance->m_voxel_bindings.end()) {
		return voxel_binding->node;
	}

	return {};
}

auto Simulator::colliderFor(BodyID body, ShapeID shape) -> toast::Box<toast::Node> {
	if (!instance) {
		return {};
	}

	for (const NodeBinding& binding : instance->m_node_bindings) {
		if (binding.body != body) {
			continue;
		}

		const auto collider = std::ranges::find(binding.colliders, shape, &ColliderBinding::shape);

		if (collider != binding.colliders.end() && collider->node.exists()) {
			return collider->node;
		}

		return {};
	}

	for (const VoxelNodeBinding& binding : instance->m_voxel_bindings) {
		if (binding.body == body && binding.shape == shape && binding.node.exists()) {
			return binding.node;
		}
	}

	return {};
}

auto Simulator::mainThreadMutationAllowed() const -> bool {
	const SimulationPhase phase = m_phase.load(std::memory_order_relaxed);
	if (phase == SimulationPhase::idle) {
		m_owner_thread = std::this_thread::get_id();
	}
	const bool is_owner_thread = std::this_thread::get_id() == m_owner_thread;
	const bool workers_are_idle = phase != SimulationPhase::worker_execution;
	TOAST_ASSERT(is_owner_thread, "Physics", "Physics-owned data may only be mutated from the simulator thread");
	TOAST_ASSERT(workers_are_idle, "Physics", "Physics-owned data may not be mutated while worker jobs are executing");
	return is_owner_thread && workers_are_idle;
}

auto Simulator::isQuiet() const -> bool {
	if (not m_damage_commands.empty() || not m_pending_fragments.empty()) {
		return false;
	}
	for (const BodySlot& slot : m_bodies) {
		if (not slot.occupied || not slot.body.enabled) {
			continue;
		}
		if ((slot.body.type == BodyType::dynamic_body && slot.body.awake) ||
		    (slot.body.type == BodyType::kinematic_body && isMovingKinematic(slot.body))) {
			return false;
		}
	}
	return true;
}

void Simulator::tick() {
	ZoneScopedN("physics::Step");
	if (not mainThreadMutationAllowed()) {
		return;
	}
	PhaseScope step_phase {*this, SimulationPhase::idle, SimulationPhase::mutation};
	runPendingRequests();
	m_profile = {};
	++m_tick_index;

	const auto tick_start = std::chrono::steady_clock::now();
	const auto elapsed_ms = [](std::chrono::steady_clock::time_point from, std::chrono::steady_clock::time_point to) {
		return std::chrono::duration<double, std::milli>(to - from).count();
	};

	const float dt = static_cast<float>(Accumulator::fixedDelta());

	reapFragments();
	syncEnabledState();
	syncJointNodes();
	applyDamageCommands();
	const auto after_damage = std::chrono::steady_clock::now();
	m_profile.damage_apply_ms = elapsed_ms(tick_start, after_damage);

	auto connectivity_results = runConnectivityAnalysis();
	const auto after_connectivity = std::chrono::steady_clock::now();
	m_profile.connectivity_ms = elapsed_ms(after_damage, after_connectivity);

	queuePendingFragments(connectivity_results);
	spawnBudgetedFragments();
	enforceFragmentBudget(dt);
	fadeFragmentGlow(dt);
	despawnSettledFragments(dt);
	destroyFallenBodies();
	checkJointAnchors();

	const bool quiet = isQuiet();
	if (not quiet) {
		integrate(dt);
	}
	checkTriggers();

	{
		PhaseScope worker_phase {*this, SimulationPhase::mutation, SimulationPhase::worker_execution};
		const CollisionWorldView world {
		  .bodies = m_bodies, .shapes = m_shapes, .voxel_shapes = m_voxel_shapes, .excluded_pairs = m_excluded_pairs
		};
		const auto candidates = m_broad_phase.findPairs(world);
		if (not quiet) {
			m_manifolds = generateManifoldsAsync(world, candidates);
			adjustJointContacts(m_manifolds);
		}
	}
	const auto after_narrow = std::chrono::steady_clock::now();
	m_profile.narrow_phase_ms = elapsed_ms(after_connectivity, after_narrow);

	if (not quiet) {
		updateCache(m_manifolds);
	}
	const auto after_cache = std::chrono::steady_clock::now();
	m_profile.cache_update_ms = elapsed_ms(after_narrow, after_cache);

	wakeDisturbedSleepers(dt);
	wakeJointPartners();
	unlockDisturbedFragments();
	const auto after_wake = std::chrono::steady_clock::now();
	m_profile.wake_groups_ms = elapsed_ms(after_cache, after_wake);

	// resolve
	m_islands.clear();
	std::vector<SimulationIsland>* islands = &m_islands;
	auto after_prepare = after_wake;
	auto after_islands = after_wake;
	if (not quiet) {
		auto& constraints = prepareConstraints(m_manifolds);
		prepareJoints(dt);
		after_prepare = std::chrono::steady_clock::now();
		m_profile.prepare_constraints_ms = elapsed_ms(after_wake, after_prepare);

		islands = &buildIslands(m_manifolds, constraints);
		after_islands = std::chrono::steady_clock::now();
		m_profile.build_islands_ms = elapsed_ms(after_prepare, after_islands);

		solveIslands(*islands);
		breakOverloadedJoints(dt);
	}
	syncLevitationExclusions();
	const auto after_solve = std::chrono::steady_clock::now();
	m_profile.island_solve_ms = elapsed_ms(after_islands, after_solve);

	if (not quiet) {
		convertImpulsesToDamage(*islands);
	}
	const auto after_damage_conversion = std::chrono::steady_clock::now();

	updateSleeping(dt);
	m_profile.sleep_update_ms = elapsed_ms(after_damage_conversion, std::chrono::steady_clock::now());
	m_profile.solve_ms = elapsed_ms(after_narrow, std::chrono::steady_clock::now());

	m_profile.manifold_count = m_manifolds.size();
	m_profile.voxel_shape_count = static_cast<size_t>(std::ranges::count_if(m_shapes, [](const ShapeSlot& s) {
		return s.occupied && s.shape.type == ShapeType::voxel;
	}));
	size_t rigidbody_count = 0;
	size_t awake_rigidbody_count = 0;
	for (const BodySlot& b : m_bodies) {
		if (!b.occupied) {
			continue;
		}
		++m_profile.body_count;
		if (b.body.type == BodyType::dynamic_body && b.body.enabled) {
			++rigidbody_count;
			awake_rigidbody_count += b.body.awake ? 1 : 0;
		}
	}
	// Static and kinematic bodies never sleep, so only dynamic ones say anything about sleeping
	m_profile.dynamic_body_count = rigidbody_count;
	m_profile.awake_body_count = awake_rigidbody_count;
	TracyPlot("physics::Rigidbodies", static_cast<int64_t>(rigidbody_count));
	TracyPlot("physics::Awake rigidbodies", static_cast<int64_t>(awake_rigidbody_count));
	const voxel::BrickPool& pool = voxel::runtimeBrickPool();
	m_profile.brick_pool_allocated = pool.allocatedCount();
	m_profile.brick_pool_capacity = pool.capacity();

	// push poses after simulation settles
	publishTransforms();
	publishJoints();
	flushContactNotices();
	publishVoxelRenderRecords();
	m_query_snapshot_dirty.store(true, std::memory_order_release);
	m_profile.tick_ms = elapsed_ms(tick_start, std::chrono::steady_clock::now());
	publishProfile(*islands);
	FrameMarkNamed("PhysicsStep");
}

void Simulator::publishProfile(std::span<const SimulationIsland> islands) {
	ZoneScopedN("physics::PublishProfile");
	m_published_profile = m_profile;
#if defined(TOAST_DEV_TOOLS)
	if (tunables().debug_window) {
		captureDebugSnapshot(islands);
	}
#else
	(void)islands;
#endif
}

void Simulator::clearFragmentFromSource(
    ShapeID shape_id, VoxelShapeData& data, voxel::Volume& source, const DetachedComponent& component,
    const RemovedVoxels* already_removed, std::vector<glm::ivec3>* deferred_dirty
) {
	ZoneScoped;

	{
		std::scoped_lock voxel_lock {voxelDataMutex()};

		const RemovedVoxels removed = already_removed != nullptr
		                                  ? *already_removed
		                                  : discardComponent(source, component, voxel::densityTable(data.palette, data.materials));
		data.moments -= removed.moments;
		data.solid_voxel_count -= std::min(data.solid_voxel_count, removed.voxels);
	}

	std::vector<glm::ivec3> dirty_bricks;
	std::vector<glm::ivec3>& dirty = deferred_dirty != nullptr ? *deferred_dirty : dirty_bricks;
	dirty.reserve(dirty.size() + component.pieces.size());
	for (const auto& p : component.pieces) {
		dirty.emplace_back(p.brick);
	}
	if (deferred_dirty == nullptr) {
		finishSourceCarve(shape_id, data, source, dirty_bricks);
	}
}

void Simulator::finishSourceCarve(
    ShapeID shape_id, VoxelShapeData& data, voxel::Volume& source, std::span<const glm::ivec3> dirty_bricks
) {
	ZoneScoped;
	ZoneValue(static_cast<uint64_t>(dirty_bricks.size()));

	{
		std::scoped_lock voxel_lock {voxelDataMutex()};
		// Not tryCollapseUniform here since clearing a voxel only unfills a brick and never passes isFull
		data.surface.repairBricks(source, dirty_bricks);
	}

	// Carving does not bump the shape revision so its contacts stay warm
	++data.surface_revision;

	if (data.solid_voxel_count == 0) {
		noteVoxelShapeEmptied(shape_id);
	}

	auto* shape = tryGetShape(shape_id);
	if (shape == nullptr) {
		return;
	}
	shape->voxel.local_bounds = computeOccupiedBounds(source);

	auto* body = tryGetBody(shape->owner);
	if (body == nullptr || body->type != BodyType::dynamic_body) {
		return;
	}
	if (source.solidVoxelCount() == 0) {
		retireVoxelBody(shape->owner);
		return;
	}
	if (debrisIfSmall(shape_id)) {
		return;
	}
	rebuildMassProperties(shape->owner);
}

auto Simulator::debrisIfSmall(ShapeID shape_id) -> bool {
	const Shape* shape = tryGetShape(shape_id);
	VoxelShapeData* data = shape != nullptr && shape->type == ShapeType::voxel ? tryGetVoxelData(shape->voxel.data) : nullptr;
	const Body* body = shape != nullptr ? tryGetBody(shape->owner) : nullptr;
	if (data == nullptr || data->volume == nullptr || body == nullptr || body->type != BodyType::dynamic_body) {
		return false;
	}

	// Too few voxels to be worth a rigidbody
	// convert them to debris
	const uint32_t solid = data->volume->solidVoxelCount();
	if (solid == 0 || solid >= tunables().min_fragment_voxels) {
		return false;
	}

	DetachedComponent whole;
	whole.voxel_count = solid;
	data->volume->forEachSolidBrick([&](glm::ivec3 brick, uint32_t) {
		whole.pieces.push_back({.brick = brick, .voxels = *data->volume->occupancyPointer(brick)});
	});

	emitComponentDebris(shape_id, whole, nullptr);
	shape = tryGetShape(shape_id);
	data = shape != nullptr ? tryGetVoxelData(shape->voxel.data) : nullptr;
	if (data != nullptr && data->volume != nullptr) {
		clearFragmentFromSource(shape_id, *data, *data->volume, whole);
	}
	return true;
}

void Simulator::emitDebris(
    ShapeID shape_id, std::span<const DebrisVoxel> voxels, const DebrisBlast* blast, const FragmentPush* push, uint64_t seed,
    bool together
) {
	ZoneScopedN("physics::EmitDebris");

	const size_t cap = tunables().debris_max_spawns_per_step;
	if (voxels.empty() || m_debris_spawns.size() >= cap) {
		return;
	}
	const Shape* shape = tryGetShape(shape_id);
	if (shape == nullptr || shape->type != ShapeType::voxel) {
		return;
	}
	const VoxelShapeData* data = tryGetVoxelData(shape->voxel.data);
	const Body* body = tryGetBody(shape->owner);
	if (data == nullptr || body == nullptr) {
		return;
	}

	Rng rng {streamSeed(seed, FractureStream::debris)};
	const glm::ivec3 jitter {
	  static_cast<int32_t>(rng.below(2)), static_cast<int32_t>(rng.below(2)), static_cast<int32_t>(rng.below(2))
	};
	std::vector<DebrisCluster> clusters =
	    together ? std::vector<DebrisCluster> {wholeDebris(voxels)} : clusterDebris(voxels, jitter);

	// past the cap a random subset is kept and the rest is deleted
	const size_t room = cap - m_debris_spawns.size();
	if (clusters.size() > room) {
		for (size_t i = 0; i < room; ++i) {
			std::swap(clusters[i], clusters[i + rng.below(static_cast<uint32_t>(clusters.size() - i))]);
		}
		clusters.resize(room);
	}
	if (clusters.empty()) {
		return;
	}

	const glm::quat lattice_rotation = body->rotation * shape->voxel.local_rotation;
	const glm::vec3 world_com = body->worldCenterOfMass();
	const float energy_each =
	    blast != nullptr ? blast->energy * k_joules_per_kilojoule / static_cast<float>(clusters.size()) : 0.0f;
	const float speed_scale = tunables().debris_speed_scale;
	const float max_speed = tunables().debris_max_speed;
	const glm::vec3 push_direction = push != nullptr ? push->direction : glm::vec3 {0.0f};
	const float push_length = glm::length(push_direction);

	const auto solid_at = [&](const glm::ivec3& v) { return data->volume != nullptr && data->volume->isSolidAt(v); };
	const auto blocked_ahead = [&](const glm::vec3& from, const glm::vec3& direction, glm::vec3& normal_local) {
		glm::ivec3 previous = glm::ivec3(glm::floor(from));
		for (float t = 0.25f; t <= k_debris_lookahead_voxels; t += 0.25f) {
			const glm::ivec3 cell = glm::ivec3(glm::floor(from + (direction * t)));
			if (cell == previous) {
				continue;
			}
			if (solid_at(cell)) {
				// axis it changed the most along
				int axis = -1;
				for (int a = 0; a < 3; ++a) {
					if (cell[a] != previous[a] && (axis < 0 || std::abs(direction[a]) > std::abs(direction[axis]))) {
						axis = a;
					}
				}
				normal_local = glm::vec3(0.0f);
				normal_local[axis] = direction[axis] > 0.0f ? -1.0f : 1.0f;
				return true;
			}
			previous = cell;
		}
		return false;
	};
	const glm::quat to_lattice = glm::inverse(lattice_rotation);

	glm::vec3 mouth {0.0f};
	if (blast != nullptr) {
		const glm::vec3 dig = blast->end - blast->start;
		if (glm::length(dig) > 1.0e-4f) {
			mouth = -glm::normalize(dig);
		} else if (push_length > 1.0e-6f) {
			mouth = to_lattice * (-push_direction / push_length);
		}
	}

	m_debris_spawns.reserve(m_debris_spawns.size() + clusters.size());
	for (const DebrisCluster& cluster : clusters) {
		// the block is 2 voxels wide
		const glm::vec3 local =
		    cluster.whole ? cluster.centre * voxel::k_voxel_size : (glm::vec3(cluster.origin) + 1.0f) * voxel::k_voxel_size;
		const glm::vec3 position =
		    body->position + (body->rotation * (shape->voxel.local_center + (shape->voxel.local_rotation * local)));

		const uint32_t material_index = voxel::resolveMaterialIndex(data->palette, data->materials, cluster.material);
		const voxel::PaletteEntry& look = data->palette.entries[cluster.material];
		const float mass =
		    static_cast<float>(cluster.whole ? cluster.voxel_count : static_cast<uint32_t>(std::popcount(cluster.mask))) *
		    static_cast<float>(data->materials.materials[material_index].density) * k_voxel_volume *
		    tunables().debris_density_multiplier;

		const glm::vec3 start = local / voxel::k_voxel_size;

		// starts with the speed of the point it broke off from
		glm::vec3 velocity = body->linear_velocity + glm::cross(body->angular_velocity, position - world_com);
		glm::vec3 thrown {0.0f};

		if (blast != nullptr) {
			// thrown outward from the crater axis inside a cone
			const glm::vec3 outward = local - closestPointOnSegment(local, blast->start, blast->end);
			const float outward_length = glm::length(outward);
			const glm::vec3 radial = outward_length > 1.0e-4f ? outward / outward_length : rng.direction();
			const glm::vec3 axis_local =
			    glm::dot(mouth, mouth) > 0.0f ? glm::normalize(mouth + (radial * k_debris_mouth_spread)) : radial;
			const glm::vec3 axis = body->rotation * (shape->voxel.local_rotation * axis_local);
			float speed = debrisSpeed(energy_each * k_debris_ejecta_share, mass, speed_scale, max_speed);
			if (blast->max_speed > 0.0f) {
				speed = std::min(speed, blast->max_speed);
			}
			const float fling = rng.uniform();
			speed *= glm::mix(k_debris_min_fling, 1.0f, fling * fling * fling);
			thrown += debrisConeDirection(axis, rng, k_debris_cone_spread) * speed;
		}
		glm::vec3 push_normal {0.0f};
		const bool push_open =
		    push_length > 1.0e-6f &&
		    (blast == nullptr || not blocked_ahead(start, to_lattice * (push_direction / push_length), push_normal));
		if (push != nullptr && push_open && mass > 0.0f) {
			float speed = std::min({push->speed, push->max_impulse / mass, max_speed});
			if (not together) {
				speed *= rng.range(k_debris_min_fling, 1.0f);
			}
			if (std::isfinite(speed) && speed > 0.0f) {
				thrown += (push_direction / push_length) * speed;
			}
		}

		const float scale = cluster.whole ? cluster.scale : rng.range(k_debris_min_scale, 1.0f);
		if (not together && data->volume != nullptr) {
			for (int pass = 0; pass < 2; ++pass) {
				const float speed = glm::length(thrown);
				if (speed < 1.0e-3f) {
					break;
				}
				glm::vec3 normal_local {0.0f};
				if (not blocked_ahead(start, to_lattice * (thrown / speed), normal_local)) {
					break;
				}

				const glm::vec3 normal = lattice_rotation * normal_local;
				const float into = glm::dot(thrown, normal);
				if (into >= 0.0f) {
					break;
				}
				thrown -= into * normal;
			}
		}

		if (const float speed = glm::length(thrown); speed > max_speed) {
			thrown *= max_speed / speed;
		}
		velocity += thrown;

		m_debris_spawns.push_back(
		    DebrisSpawn {
		      .position = position,
		      .rotation = lattice_rotation,
		      .velocity = velocity,
		      .angular_velocity = together
					                        ? body->angular_velocity
					                        : rng.direction() * rng.range(0.0f, std::min(k_debris_max_spin, tunables().debris_max_spin)),
		      .mask = cluster.mask,
		      .material = cluster.material,
		      .albedo_roughness = static_cast<uint32_t>(look.albedo_r) | (static_cast<uint32_t>(look.albedo_g) << 8u) |
					                    (static_cast<uint32_t>(look.albedo_b) << 16u) | (static_cast<uint32_t>(look.roughness) << 24u),
		      .metallic = look.metallic,
		      .reflectivity = look.reflectivity,
		      .glass = voxel::isGlass(look),
		      .alpha = look.alpha,
		      .ior = look.ior,
		      .emissive = voxel::emissiveIntensity(data->palette, cluster.material),
		      .scale = scale,
		      .mass = mass,
		    }
		);
	}
}

void Simulator::emitComponentDebris(ShapeID shape_id, const DetachedComponent& component, const FragmentPush* push) {
	const Shape* shape = tryGetShape(shape_id);
	const VoxelShapeData* data = shape != nullptr && shape->type == ShapeType::voxel ? tryGetVoxelData(shape->voxel.data) : nullptr;
	if (data == nullptr || data->volume == nullptr) {
		return;
	}

	std::vector<DebrisVoxel> voxels;
	voxels.reserve(component.voxel_count);
	for (const voxel::BrickPiece& piece : component.pieces) {
		const voxel::BrickOccupancy* occupancy = data->volume->occupancyPointer(piece.brick);
		if (occupancy == nullptr) {
			continue;
		}
		const voxel::BrickOccupancy mask = piece.voxels & *occupancy;
		const glm::ivec3 base = piece.brick * static_cast<int32_t>(voxel::k_brick_dim);
		voxel::forEachSetVoxel(mask, [&](uint32_t, uint32_t x, uint32_t y, uint32_t z) {
			const glm::ivec3 v = base + glm::ivec3(glm::uvec3(x, y, z));
			voxels.push_back({.voxel = v, .material = data->volume->materialAt(v)});
		});
	}
	if (voxels.empty()) {
		return;
	}

	const uint64_t seed = fractureSeed(shape->owner, shape_id, glm::vec3(voxels.front().voxel) * voxel::k_voxel_size, m_tick_index);
	emitDebris(shape_id, voxels, nullptr, push, seed, true);
}

auto Simulator::takeDebrisSpawns() -> std::vector<DebrisSpawn> {
	return std::exchange(m_debris_spawns, {});
}

auto Simulator::takeDebrisPushes() -> std::vector<DebrisPush> {
	return std::exchange(m_debris_pushes, {});
}

auto Simulator::voxelNodeFor(ShapeID shape) -> toast::VoxelNode* {
	const auto binding = std::ranges::find(m_voxel_bindings, shape, &VoxelNodeBinding::shape);
	return binding != m_voxel_bindings.end() && binding->node.exists() ? &*binding->node : nullptr;
}

void Simulator::retireVoxelBody(BodyID id) {
	ZoneScopedN("physics::RetireVoxelBody");

	Body* body = tryGetBody(id);
	if (body == nullptr) {
		return;
	}

	body->enabled = false;
	body->awake = false;
	body->linear_velocity = {};
	body->angular_velocity = {};

	for (ShapeSlot& slot : m_shapes) {
		if (slot.occupied && slot.shape.owner == id) {
			slot.shape.enabled = false;

			if (slot.shape.type == ShapeType::voxel) {
				const VoxelShapeData* data = tryGetVoxelData(slot.shape.voxel.data);
				if (data != nullptr && data->fragment_sequence != 0) {
					m_doomed_fragments.push_back(id);
				}
			}
		}
	}
}

void Simulator::destroyFragmentsOf(BodyID origin) {
	ZoneScopedN("physics::DestroyFragmentsOf");

	if (not valid(origin)) {
		return;
	}

	std::vector<BodyID> doomed;
	for (const FragmentRecord& record : m_fragments) {
		const Shape* shape = tryGetShape(record.shape);
		const VoxelShapeData* data = shape != nullptr ? tryGetVoxelData(shape->voxel.data) : nullptr;
		if (data == nullptr || data->fragment_origin != origin) {
			continue;
		}
		doomed.push_back(record.body);
	}

	for (const BodyID body : doomed) {
		destroyFragmentRecord(body);
	}

	// Static splits are not fragment records, and once the source is gone nothing draws them but they still collide
	std::vector<BodyID> doomed_splits;
	for (const ShapeID split : m_split_shapes) {
		const Shape* shape = tryGetShape(split);
		const VoxelShapeData* data = shape != nullptr ? tryGetVoxelData(shape->voxel.data) : nullptr;
		if (data != nullptr && data->fragment_origin == origin) {
			doomed_splits.push_back(shape->owner);
		}
	}
	for (const BodyID body : doomed_splits) {
		destroyBody(body);
	}
	std::erase_if(m_split_shapes, [this](ShapeID shape) { return not valid(shape); });

	std::erase_if(m_pending_fragments, [this](const PendingFragments& pending) { return not valid(pending.shape); });
	rebuildFragmentIndex();
}

void Simulator::destroyAllFragments() {
	ZoneScopedN("physics::DestroyAllFragments");

	std::vector<BodyID> doomed;
	doomed.reserve(m_fragments.size() + m_split_shapes.size());
	for (const FragmentRecord& record : m_fragments) {
		doomed.push_back(record.body);
	}
	for (const ShapeID split : m_split_shapes) {
		if (const Shape* shape = tryGetShape(split); shape != nullptr) {
			doomed.push_back(shape->owner);
		}
	}
	for (const BodyID body : doomed) {
		if (valid(body)) {
			destroyBody(body);
		}
	}

	m_fragments.clear();
	m_fragment_index.clear();
	m_split_shapes.clear();
	m_pending_fragments.clear();
	m_doomed_fragments.clear();
}

void Simulator::destroyFragmentRecord(BodyID id) {
	recheckNeighborsOf(id);
	destroyBody(id);
	std::erase_if(m_fragments, [id](const FragmentRecord& record) { return record.body == id; });
}

void Simulator::rebuildFragmentIndex() {
	m_fragment_index.clear();
	m_fragment_index.reserve(m_fragments.size());
	for (size_t i = 0; i < m_fragments.size(); ++i) {
		m_fragment_index[m_fragments[i].body.slot] = i;
	}
}

void Simulator::refreshAllPalettes() {
	if (not mainThreadMutationAllowed()) {
		return;
	}

	// refreshPalette takes the voxel lock itself
	std::vector<uint64_t> palette_uids;
	{
		std::scoped_lock voxel_lock {voxelDataMutex()};
		for (const ShapeSlot& slot : m_shapes) {
			if (not slot.occupied || slot.shape.type != ShapeType::voxel) {
				continue;
			}
			const VoxelShapeData* data = tryGetVoxelData(slot.shape.voxel.data);
			if (data != nullptr && data->palette_uid != 0) {
				palette_uids.push_back(data->palette_uid);
			}
		}
	}
	std::ranges::sort(palette_uids);
	palette_uids.erase(std::ranges::unique(palette_uids).begin(), palette_uids.end());

	for (const uint64_t uid : palette_uids) {
		refreshPalette(uid);
	}
}

void Simulator::refreshPalette(uint64_t palette_uid) {
	ZoneScopedN("physics::RefreshPalette");

	if (palette_uid == 0 || not mainThreadMutationAllowed()) {
		return;
	}
	const auto asset = assets::load<assets::VoxelPalette>(toast::UID(palette_uid));
	if (not asset.hasValue()) {
		return;
	}

	// Copied before the voxel lock since materialLibrary() may load physics material assets
	const voxel::Palette palette = asset->palette();
	const voxel::MaterialLibrary materials = asset->materialLibrary();
	if (not voxel::validateLibrary(materials).empty() || not voxel::validatePalette(palette, materials).empty()) {
		TOAST_WARN("Physics", "Reloaded voxel palette {} is invalid, bodies keep the previous one", toast::UID(palette_uid));
		return;
	}

	std::vector<BodyID> dynamic_owners;
	{
		std::scoped_lock voxel_lock {voxelDataMutex()};
		for (const ShapeSlot& slot : m_shapes) {
			if (not slot.occupied || slot.shape.type != ShapeType::voxel) {
				continue;
			}
			VoxelShapeData* data = tryGetVoxelData(slot.shape.voxel.data);
			if (data == nullptr || data->volume == nullptr || data->palette_uid != palette_uid) {
				continue;
			}

			data->palette = palette;
			data->materials = materials;
			data->moments = accumulateMassMoments(*data->volume, palette, materials);
			m_query_voxels_stale = true;

			const Body* body = tryGetBody(slot.shape.owner);
			if (body != nullptr && body->type == BodyType::dynamic_body) {
				dynamic_owners.push_back(slot.shape.owner);
			}
		}
	}

	for (const BodyID owner : dynamic_owners) {
		rebuildMassProperties(owner);
	}
}

void Simulator::reapFragments() {
	ZoneScopedN("physics::ReapFragments");

	const size_t fragment_count = m_fragments.size();
	for (const BodyID id : m_doomed_fragments) {
		destroyFragmentRecord(id);
	}
	m_doomed_fragments.clear();

	std::erase_if(m_fragments, [this](const FragmentRecord& record) { return not valid(record.body); });
	std::erase_if(m_pending_fragments, [this](const PendingFragments& pending) { return not valid(pending.shape); });

	// Picks least recently touched, not oldest created, so eviction never kills something still active
	while (not m_fragments.empty() && voxel::runtimeBrickPool().freeCount() < tunables().fragment_pool_headroom) {
		const auto oldest = std::ranges::min_element(m_fragments, {}, &FragmentRecord::sequence);
		destroyFragmentRecord(oldest->body);
		++m_profile.fragments_evicted;
	}

	// Records are only ever removed here, so an unchanged count leaves every index valid
	if (m_fragments.size() != fragment_count) {
		rebuildFragmentIndex();
	}
}

void Simulator::queuePendingFragments(std::span<const ConnectivityResult> results) {
	ZoneScopedN("physics::QueueFragments");

	for (const auto& r : results) {
		const Shape* shape = tryGetShape(r.shape);
		if (shape == nullptr || shape->type != ShapeType::voxel) {
			continue;
		}
		VoxelShapeData* data = tryGetVoxelData(shape->voxel.data);
		if (data == nullptr || data->volume == nullptr) {
			continue;
		}

		const std::optional<FragmentPush> push = std::exchange(data->pending_push, std::nullopt);

		const glm::uvec3 brick_dims = data->volume->brickDims();
		const std::vector<ComponentClass> classes = classifyComponents(
		    r.connectivity, brick_dims, data->anchor_mask, data->authored_anchors.empty() ? nullptr : &data->authored_anchors
		);

		// Extra anchored components of a static body split into their own static bodies
		// A kinematic body moves, so a static piece would be left behind and these fall as dynamic fragments instead
		const bool source_is_kinematic = [&] {
			const Body* owner = tryGetBody(shape->owner);
			return owner != nullptr && owner->type == BodyType::kinematic_body;
		}();
		std::vector<DetachedComponent> orphaned_anchored;
		auto anchored_components = buildDetachedComponents(r.connectivity, classes, brick_dims, ComponentClass::anchored);
		if (anchored_components.size() > 1) {
			const auto largest = std::ranges::max_element(anchored_components, {}, &DetachedComponent::voxel_count);
			for (auto it = anchored_components.begin(); it != anchored_components.end(); ++it) {
				if (it == largest) {
					continue;
				}
				if (source_is_kinematic) {
					orphaned_anchored.push_back(std::move(*it));
				} else if (it->voxel_count < tunables().min_static_split_voxels) {
					continue;
				} else {
					bool result = spawnStaticSplitBody(r.shape, *it);
					if (not result) {
						TOAST_WARN("Physics", "Failed to spawn static body");
					}
				}
			}

			shape = tryGetShape(r.shape);
			if (shape == nullptr || shape->type != ShapeType::voxel) {
				continue;
			}
			data = tryGetVoxelData(shape->voxel.data);
			if (data == nullptr || data->volume == nullptr) {
				continue;
			}
		}

		data->detached_components = buildDetachedComponents(r.connectivity, classes, brick_dims);
		data->detached_components.insert(
		    data->detached_components.end(),
		    std::make_move_iterator(orphaned_anchored.begin()),
		    std::make_move_iterator(orphaned_anchored.end())
		);

		// Debris sized pieces never become a tracked body
		std::vector<DetachedComponent> components_to_spawn;
		components_to_spawn.reserve(data->detached_components.size());
		for (const DetachedComponent& component : data->detached_components) {
			if (component.voxel_count < tunables().min_fragment_voxels) {
				emitComponentDebris(r.shape, component, push.has_value() ? &*push : nullptr);
				clearFragmentFromSource(r.shape, *data, *data->volume, component);
				continue;
			}
			components_to_spawn.push_back(component);
		}

		const Body* source_body = tryGetBody(shape->owner);
		const bool keeps_largest =
		    source_body != nullptr && (source_body->type == BodyType::dynamic_body || data->anchor_mask == k_anchor_null);
		if (keeps_largest && not components_to_spawn.empty()) {
			components_to_spawn.erase(std::ranges::max_element(components_to_spawn, {}, &DetachedComponent::voxel_count));
		}

		const auto existing = std::ranges::find(m_pending_fragments, r.shape, &PendingFragments::shape);
		if (components_to_spawn.empty()) {
			if (existing != m_pending_fragments.end()) {
				m_pending_fragments.erase(existing);
			}
			continue;
		}

		if (existing != m_pending_fragments.end()) {
			*existing = PendingFragments {.shape = r.shape, .components = std::move(components_to_spawn), .cursor = 0, .push = push};
		} else {
			m_pending_fragments.push_back(
			    PendingFragments {.shape = r.shape, .components = std::move(components_to_spawn), .cursor = 0, .push = push}
			);
		}
	}
}

auto Simulator::reconcileComponent(const voxel::Volume& volume, const DetachedComponent& component) const -> bool {
	uint32_t surviving = 0;
	for (const voxel::BrickPiece& piece : component.pieces) {
		const voxel::BrickOccupancy* occupancy = volume.occupancyPointer(piece.brick);
		if (occupancy == nullptr) {
			continue;
		}
		surviving += voxel::popCount(*occupancy & piece.voxels);
	}
	return surviving == component.voxel_count;
}

void Simulator::spawnBudgetedFragments() {
	ZoneScopedN("physics::SpawnFragments");

	size_t spawned_this_step = 0;
	for (auto it = m_pending_fragments.begin();
	     it != m_pending_fragments.end() && spawned_this_step < tunables().max_fragment_spawns_per_step;) {
		PendingFragments& pending = *it;
		bool pool_full = false;

		while (pending.cursor < pending.components.size() && spawned_this_step < tunables().max_fragment_spawns_per_step) {
			const DetachedComponent& component = pending.components[pending.cursor];

			const Shape* shape = tryGetShape(pending.shape);
			const VoxelShapeData* data = shape != nullptr ? tryGetVoxelData(shape->voxel.data) : nullptr;
			if (data == nullptr || data->volume == nullptr || not reconcileComponent(*data->volume, component)) {
				++pending.cursor;
				continue;
			}

			if (not spawnFragmentBody(pending.shape, component, pending.push.has_value() ? &*pending.push : nullptr)) {
				// false only means this component failed, not that the pool is full
				if (voxel::runtimeBrickPool().freeCount() == 0) {
					pool_full = true;
					break;
				}
				++pending.cursor;
				continue;
			}

			++pending.cursor;
			++spawned_this_step;
		}

		if (pool_full) {
			break;
		}

		if (pending.cursor >= pending.components.size()) {
			it = m_pending_fragments.erase(it);
		} else {
			++it;
		}
	}

	m_profile.fragments_pending = 0;
	for (const PendingFragments& pending : m_pending_fragments) {
		m_profile.fragments_pending += pending.components.size() - pending.cursor;
	}
}

namespace {

/// Approach speed into a sleeper that wakes it in sleep thresholds
constexpr float k_wake_approach = 0.75f;

/// Speed that wakes every touching sleeper in sleep thresholds
constexpr float k_wake_racing = 4.0f;

/// Speed a body leaving a sleeper needs to wake it in sleep thresholds
constexpr float k_end_looseness = 2.0f;

/// Seconds between the checks that a sleeper is still held up
constexpr float k_support_check_seconds = 1.0f;

/// Sleep age that makes the next update check the sleeper support
constexpr float k_support_check_now = 1.0e9f;

/// Contact normal component against gravity that marks the other body as resting on a sleeper
constexpr float k_resting_on_normal = 0.5f;

/// Contact normal component against gravity that counts as something below holding a body up
constexpr float k_support_normal = 0.3f;

auto supportCheckPeriod(size_t slot) -> float {
	const float phase = static_cast<float>((slot * 2654435761u) % 1024u) / 1024.0f;
	return k_support_check_seconds * (0.75f + (0.5f * phase));
}

/// Sleep time lost per second of motion in seconds gained
constexpr float k_sleep_decay = 2.0f;

/// Mirrors kEmissiveDecay in debris.slang so both kinds of debris cool alike
constexpr float k_fragment_glow_decay = 0.4f;
/// Share of the spawn glow where it snaps off so the palette stops changing
constexpr float k_fragment_glow_floor = 0.01f;

/// Empty voxels hold material 0 whose entry never glows so whole bricks are scanned
auto holdsEmissive(const voxel::Volume& volume, const voxel::Palette& palette) -> bool {
	if (palette.max_emissive <= 0.0f ||
	    std::ranges::none_of(palette.entries, [](const voxel::PaletteEntry& entry) { return entry.emissive != 0; })) {
		return false;
	}
	const auto glows = [&palette](uint8_t material) { return palette.entries[material].emissive != 0; };
	bool found = false;
	volume.forEachSolidBrick([&](glm::ivec3 brick, uint32_t) {
		if (found) {
			return;
		}
		const voxel::BrickEntry entry = volume.entryAt(brick);
		found = entry.tag() == voxel::BrickTag::uniform
		            ? glows(static_cast<uint8_t>(entry.payload()))
		            : std::ranges::any_of(std::as_const(*volume.pool()).material(entry.payload()), glows);
	});
	return found;
}

/// A small body may spin faster than a big one at the same point speed
auto effectiveAngularLimit(const Body& body, float angular_limit, float linear_reference) -> float {
	return body.extent_radius > 1.0e-3f ? std::max(angular_limit, linear_reference / body.extent_radius) : angular_limit;
}

/// Farthest point travel since a pose so a slow creep or tip never counts as rest
auto driftSince(const Body& body, const glm::vec3& center, const glm::quat& rotation) -> float {
	const float alignment = std::min(std::abs(glm::dot(body.rotation, rotation)), 1.0f);
	const float turn = 2.0f * std::sqrt(std::max(1.0f - (alignment * alignment), 0.0f));
	return glm::length(body.worldCenterOfMass() - center) + (turn * body.extent_radius);
}

}

void Simulator::enforceFragmentBudget(float dt) {
	ZoneScopedN("physics::FragmentProfile");

	// Never below the limit a fragment may sleep at on its own
	const float force_scale = std::max(tunables().fragment_sleep_scale, std::sqrt(tunables().force_sleep_slack));
	const float linear_limit = tunables().sleep_linear_threshold * force_scale;
	const float angular_limit = tunables().sleep_angular_threshold * force_scale;

	size_t active = 0;
	for (FragmentRecord& record : m_fragments) {
		const Body* body = tryGetBody(record.body);
		if (body == nullptr || not body->enabled || not body->awake) {
			record.rest_seconds = 0.0f;
			continue;
		}
		++active;
		const float body_angular_limit = effectiveAngularLimit(*body, angular_limit, linear_limit);
		const bool nearly_at_rest =
		    glm::dot(body->linear_velocity, body->linear_velocity) < linear_limit * linear_limit &&
		    glm::dot(body->angular_velocity, body->angular_velocity) < body_angular_limit * body_angular_limit;
		if (record.rest_seconds > 0.0f && driftSince(*body, record.rest_center, record.rest_rotation) > tunables().sleep_drift) {
			record.rest_seconds = 0.0f;
		} else if (nearly_at_rest) {
			if (record.rest_seconds <= 0.0f) {
				record.rest_center = body->worldCenterOfMass();
				record.rest_rotation = body->rotation;
			}
			record.rest_seconds += dt;
		} else {
			record.rest_seconds = std::max(record.rest_seconds - (dt * k_sleep_decay), 0.0f);
		}
	}

	// Sustained rest only so a fresh spawn or the top of a hop never freezes mid air
	for (const FragmentRecord& record : m_fragments) {
		if (active <= tunables().max_active_fragments) {
			break;
		}
		if (record.rest_seconds < tunables().sleep_delay) {
			continue;
		}
		Body* body = tryGetBody(record.body);
		if (body == nullptr || not body->enabled || not body->awake) {
			continue;
		}
		const size_t slot = record.body.slot;
		if (body->gravity_scale != 0.0f && (slot >= m_body_supported.size() || m_body_supported[slot] == 0)) {
			continue;
		}
		if (slot < m_sleep_blocked.size() && m_sleep_blocked[slot] != 0) {
			continue;
		}
		body->sleep_locked = true;
		sleepBody(record.body);
		--active;
	}

	size_t sleep_locked = 0;
	for (const FragmentRecord& record : m_fragments) {
		const Body* body = tryGetBody(record.body);
		if (body != nullptr && body->sleep_locked) {
			++sleep_locked;
		}
	}
	m_profile.fragments_active = active;
	m_profile.fragments_sleep_locked = sleep_locked;
}

void Simulator::unlockSleep(BodyID id) {
	// no reordering, a rotate here used to cost O(m_fragments) per wake
	const auto it = m_fragment_index.find(id.slot);
	if (it == m_fragment_index.end() || it->second >= m_fragments.size() || m_fragments[it->second].body != id) {
		return;
	}

	if (Body* body = tryGetBody(id)) {
		body->sleep_locked = false;
	}
	wakeBody(id);

	m_fragments[it->second].sequence = m_next_fragment_sequence++;
}

auto Simulator::spawnFragmentBody(
    ShapeID source_shape_id, const DetachedComponent& component, const FragmentPush* push, std::vector<glm::ivec3>* deferred_dirty
) -> bool {
	ZoneScopedN("physics::SpawnFragment");
	ZoneValue(static_cast<uint64_t>(component.voxel_count));

	Shape* shape = tryGetShape(source_shape_id);
	if (shape == nullptr) {
		return true;
	}
	VoxelShapeData* data = tryGetVoxelData(shape->voxel.data);
	if (data == nullptr || data->volume == nullptr) {
		return true;
	}
	Body* body = tryGetBody(shape->owner);
	if (body == nullptr) {
		return true;
	}

	glm::vec3 position = body->position;
	glm::quat rotation = body->rotation;
	glm::vec3 linear_velocity = body->linear_velocity;
	glm::vec3 angular_velocity = body->angular_velocity;
	glm::vec3 world_com = body->worldCenterOfMass();
	glm::vec3 local_center = shape->voxel.local_center;
	glm::quat local_rotation = shape->voxel.local_rotation;
	voxel::Palette palette = data->palette;
	voxel::MaterialLibrary materials = data->materials;
	const uint64_t palette_uid = data->palette_uid;
	const BodyID origin = valid(data->fragment_origin) ? data->fragment_origin : shape->owner;

	const DensityTable densities = voxel::densityTable(palette, materials);
	auto extracted_fragment = [&] {
		std::scoped_lock voxel_lock {voxelDataMutex()};
		return extractFragmentVolume(*data->volume, component, densities);
	}();
	if (not extracted_fragment.has_value()) {
		++m_profile.fragment_spawn_failures;
		TOAST_WARN(
		    "Physics",
		    "Fragment body could not be extracted from shape {}: the runtime brick pool is out of bricks",
		    source_shape_id.slot
		);
		return false;
	}

	ExtractedFragment& extracted = *extracted_fragment;
	const glm::ivec3 source_shift = extracted.offset * static_cast<int32_t>(voxel::k_brick_dim);
	const RemovedVoxels removed {
	  .moments = extracted.moments.shifted(source_shift.x, source_shift.y, source_shift.z),
	  .voxels = extracted.voxels,
	};

	glm::vec3 origin_local = glm::vec3(extracted.offset) * static_cast<float>(voxel::k_brick_dim) * voxel::k_voxel_size;
	glm::quat frag_rotation = glm::normalize(rotation * local_rotation);
	glm::vec3 frag_pos = position + rotation * (local_center + local_rotation * origin_local);
	const int debris_layer = component.voxel_count >= tunables().large_debris_min_voxels ? large_debris_layer : small_debris_layer;
	// clang-format off
	auto frag_body = createBody(BodyDescriptor {
		.type = BodyType::dynamic_body,
		.position = frag_pos,
		.rotation = frag_rotation,
		.angular_velocity = angular_velocity,
		.layers = {.included = layerBit(default_layer) | layerBit(debris_layer), .excluded = 0},
	});
	// clang-format on

	// A failed spawn gives the bricks back
	const auto restore_to_source = [&](voxel::Volume& fragment_volume) {
		const Shape* source_shape = tryGetShape(source_shape_id);
		VoxelShapeData* source_data = source_shape != nullptr ? tryGetVoxelData(source_shape->voxel.data) : nullptr;
		if (source_data != nullptr && source_data->volume != nullptr) {
			std::scoped_lock voxel_lock {voxelDataMutex()};
			restoreFragment(*source_data->volume, fragment_volume, extracted.offset);
		}
	};

	if (not valid(frag_body)) {
		restore_to_source(extracted.volume);
		return true;
	}

	auto owned_volume = std::make_unique<voxel::Volume>(std::move(extracted.volume));
	const ShapeID frag_shape =
	    createVoxelShapeInternal(frag_body, VoxelShape {}, nullptr, owned_volume, palette, materials, &extracted.moments);
	if (not valid(frag_shape)) {
		destroyBody(frag_body);
		restore_to_source(*owned_volume);
		return true;
	}
	float glow_floor = 0.0f;
	if (const Shape* stored = tryGetShape(frag_shape)) {
		if (VoxelShapeData* frag_data = tryGetVoxelData(stored->voxel.data)) {
			frag_data->fragment_origin = origin;
			frag_data->fragment_sequence = m_next_fragment_sequence;
			frag_data->palette_uid = palette_uid;
			std::scoped_lock voxel_lock {voxelDataMutex()};
			if (frag_data->volume != nullptr && holdsEmissive(*frag_data->volume, frag_data->palette)) {
				glow_floor = frag_data->palette.max_emissive * k_fragment_glow_floor;
			}
		}
	}
	m_fragment_index[frag_body.slot] = m_fragments.size();
	m_fragments.push_back(
	    FragmentRecord {.body = frag_body, .shape = frag_shape, .sequence = m_next_fragment_sequence, .glow_floor = glow_floor}
	);
	++m_next_fragment_sequence;

	shape = tryGetShape(source_shape_id);
	if (shape != nullptr) {
		if (VoxelShapeData* source_data = tryGetVoxelData(shape->voxel.data)) {
			clearFragmentFromSource(source_shape_id, *source_data, *source_data->volume, component, &removed, deferred_dirty);
		}
	}
	if (toast::VoxelNode* node = voxelNodeFor(source_shape_id)) {
		node->m_pending_events.broken_pieces.push_back(static_cast<int>(component.voxel_count));
		node->queueEvents();
	}

	rebuildMassProperties(frag_body);

	++m_profile.fragments_spawned;

	if (auto* b = tryGetBody(frag_body)) {
		glm::vec3 frag_com_world = b->worldCenterOfMass();
		glm::vec3 r = frag_com_world - world_com;
		b->linear_velocity = linear_velocity + glm::cross(angular_velocity, r);
	}

	if (const Body* chunk = push != nullptr ? tryGetBody(frag_body) : nullptr) {
		constexpr uint32_t k_push_min_voxels = 2;
		const float mass_share =
		    static_cast<float>(std::min(component.voxel_count, k_push_min_voxels)) / static_cast<float>(k_push_min_voxels);

		const glm::vec3 linear_before = chunk->linear_velocity;
		const glm::vec3 angular_before = chunk->angular_velocity;
		pushBody(
		    frag_body, push->point.value_or(chunk->worldCenterOfMass()), push->direction, push->speed, push->max_impulse * mass_share
		);

		if (Body* pushed = tryGetBody(frag_body); pushed != nullptr && pushed->extent_radius > 1.0e-3f) {
			const glm::vec3 spin_gain = pushed->angular_velocity - angular_before;
			const float spin = glm::length(spin_gain);
			const float spin_limit = glm::length(pushed->linear_velocity - linear_before) / pushed->extent_radius;
			if (spin > spin_limit) {
				pushed->angular_velocity = angular_before + (spin_gain * (spin_limit / spin));
			}
		}
	}

	return true;
}

auto Simulator::spawnStaticSplitBody(ShapeID source_shape_id, const DetachedComponent& component) -> bool {
	ZoneScopedN("physics::SpawnStaticSplit");
	ZoneValue(static_cast<uint64_t>(component.voxel_count));

	Shape* shape = tryGetShape(source_shape_id);
	if (shape == nullptr) {
		return true;
	}
	VoxelShapeData* data = tryGetVoxelData(shape->voxel.data);
	if (data == nullptr || data->volume == nullptr) {
		return true;
	}
	Body* body = tryGetBody(shape->owner);
	if (body == nullptr) {
		return true;
	}

	glm::vec3 position = body->position;
	glm::quat rotation = body->rotation;
	glm::vec3 local_center = shape->voxel.local_center;
	glm::quat local_rotation = shape->voxel.local_rotation;
	voxel::Palette palette = data->palette;
	voxel::MaterialLibrary materials = data->materials;
	const uint64_t palette_uid = data->palette_uid;
	// The renderer only draws a fragment whose origin a node owns, so pieces broken off this split need the source origin
	const BodyID origin = valid(data->fragment_origin) ? data->fragment_origin : shape->owner;

	const DensityTable densities = voxel::densityTable(palette, materials);
	auto extracted_fragment = [&] {
		std::scoped_lock voxel_lock {voxelDataMutex()};
		return extractFragmentVolume(*data->volume, component, densities);
	}();
	if (not extracted_fragment.has_value()) {
		TOAST_WARN(
		    "Physics",
		    "Static split body could not be extracted from shape {}: the runtime brick pool is out of bricks",
		    source_shape_id.slot
		);
		return false;
	}

	ExtractedFragment& extracted = *extracted_fragment;
	const glm::ivec3 source_shift = extracted.offset * static_cast<int32_t>(voxel::k_brick_dim);
	const RemovedVoxels removed {
	  .moments = extracted.moments.shifted(source_shift.x, source_shift.y, source_shift.z),
	  .voxels = extracted.voxels,
	};

	const glm::vec3 origin_local = glm::vec3(extracted.offset) * static_cast<float>(voxel::k_brick_dim) * voxel::k_voxel_size;
	const glm::quat piece_rotation = glm::normalize(rotation * local_rotation);
	const glm::vec3 piece_pos = position + rotation * (local_center + local_rotation * origin_local);
	const LayerFilter source_layers = body->layers;

	// clang-format off
	auto split_body = createBody(BodyDescriptor {
		.type = BodyType::static_body,
		.position = piece_pos,
		.rotation = piece_rotation,
		.layers = source_layers,
	});
	// clang-format on
	// A failed spawn gives the bricks back
	const auto restore_to_source = [&](voxel::Volume& fragment_volume) {
		const Shape* source_shape = tryGetShape(source_shape_id);
		VoxelShapeData* source_data = source_shape != nullptr ? tryGetVoxelData(source_shape->voxel.data) : nullptr;
		if (source_data != nullptr && source_data->volume != nullptr) {
			std::scoped_lock voxel_lock {voxelDataMutex()};
			restoreFragment(*source_data->volume, fragment_volume, extracted.offset);
		}
	};

	if (not valid(split_body)) {
		restore_to_source(extracted.volume);
		return true;
	}

	auto owned_volume = std::make_unique<voxel::Volume>(std::move(extracted.volume));
	const ShapeID split_shape =
	    createVoxelShapeInternal(split_body, VoxelShape {}, nullptr, owned_volume, palette, materials, &extracted.moments);
	if (not valid(split_shape)) {
		destroyBody(split_body);
		restore_to_source(*owned_volume);
		return true;
	}
	if (const Shape* stored = tryGetShape(split_shape)) {
		if (VoxelShapeData* split_data = tryGetVoxelData(stored->voxel.data)) {
			split_data->fragment_origin = origin;
			split_data->palette_uid = palette_uid;
		}
	}
	m_split_shapes.push_back(split_shape);

	shape = tryGetShape(source_shape_id);
	if (shape != nullptr) {
		if (VoxelShapeData* source_data = tryGetVoxelData(shape->voxel.data)) {
			clearFragmentFromSource(source_shape_id, *source_data, *source_data->volume, component, &removed);
		}
	}

	++m_profile.static_splits_spawned;

	return true;
}

auto Simulator::ownedVoxelShapes() -> std::span<const uint32_t> {
	std::erase_if(m_split_shapes, [this](ShapeID shape) { return not valid(shape); });
	m_owned_shape_slots.clear();
	for (const FragmentRecord& record : m_fragments) {
		if (valid(record.shape)) {
			m_owned_shape_slots.push_back(record.shape.slot);
		}
	}
	for (const ShapeID shape : m_split_shapes) {
		m_owned_shape_slots.push_back(shape.slot);
	}
	std::ranges::sort(m_owned_shape_slots);
	m_owned_shape_slots.erase(std::unique(m_owned_shape_slots.begin(), m_owned_shape_slots.end()), m_owned_shape_slots.end());
	return m_owned_shape_slots;
}

void Simulator::fadeFragmentGlow(float dt) {
	if (std::ranges::none_of(m_fragments, [](const FragmentRecord& record) { return record.glow_floor > 0.0f; })) {
		return;
	}
	ZoneScopedN("physics::FadeFragmentGlow");

	const float fade = std::exp(-dt / k_fragment_glow_decay);
	// The renderer reads fragment palettes under this lock
	std::scoped_lock voxel_lock {voxelDataMutex()};
	for (FragmentRecord& record : m_fragments) {
		if (record.glow_floor <= 0.0f) {
			continue;
		}
		const Shape* shape = tryGetShape(record.shape);
		VoxelShapeData* data = shape != nullptr ? tryGetVoxelData(shape->voxel.data) : nullptr;
		if (data == nullptr) {
			record.glow_floor = 0.0f;
			continue;
		}
		data->palette.max_emissive *= fade;
		if (data->palette.max_emissive < record.glow_floor) {
			data->palette.max_emissive = 0.0f;
			record.glow_floor = 0.0f;
		}
		++data->palette.revision;
	}
}

void Simulator::despawnSettledFragments(float dt) {
	ZoneScopedN("physics::DespawnSettledFragments");

	std::vector<BodyID> doomed;
	for (const uint32_t shape_slot : ownedVoxelShapes()) {
		const ShapeSlot& slot = m_shapes[shape_slot];
		if (not slot.occupied || slot.shape.type != ShapeType::voxel) {
			continue;
		}
		VoxelShapeData* data = tryGetVoxelData(slot.shape.voxel.data);
		if (data == nullptr || not valid(data->fragment_origin)) {
			continue;
		}

		const Body* body = tryGetBody(slot.shape.owner);
		// Static splits carry an origin too but stay anchored in the world
		if (body == nullptr || not body->enabled || body->awake || body->type != BodyType::dynamic_body) {
			data->fragment_sleep_seconds = 0.0f;
			continue;
		}

		data->fragment_sleep_seconds += dt;
		if (data->solid_voxel_count <= tunables().fragment_despawn_max_voxels &&
		    data->fragment_sleep_seconds >= tunables().fragment_despawn_settle_seconds) {
			doomed.push_back(slot.shape.owner);
		}
	}

	for (const BodyID id : doomed) {
		recheckNeighborsOf(id);
		destroyBody(id);
	}
	m_profile.fragments_despawned = doomed.size();
}

void Simulator::destroyFallenBodies() {
	ZoneScopedN("physics::DestroyFallenBodies");

	const float kill_z = tunables().kill_plane_z;
	if (not std::isfinite(kill_z)) {
		return;
	}

	std::erase_if(m_scheduled_kills, [this](BodyID id) { return not valid(id); });

	std::vector<toast::Box<Rigidbody>> fallen_nodes;
	for (const NodeBinding& binding : m_node_bindings) {
		const Body* body = tryGetBody(binding.body);
		if (body != nullptr && body->enabled && body->type == BodyType::dynamic_body && body->position.z < kill_z &&
		    binding.node.exists() && std::ranges::find(m_scheduled_kills, binding.body) == m_scheduled_kills.end()) {
			fallen_nodes.push_back(binding.node);
			m_scheduled_kills.push_back(binding.body);
		}
	}

	std::vector<BodyID> fallen_fragments;
	for (const FragmentRecord& fragment : m_fragments) {
		const Body* body = tryGetBody(fragment.body);
		if (body != nullptr && body->position.z < kill_z) {
			fallen_fragments.push_back(fragment.body);
		}
	}

	for (toast::Box<Rigidbody>& node : fallen_nodes) {
		event::send<event::CacheNode>(*node);
		event::send<event::DestroyNode>(*node);
	}
	for (const BodyID id : fallen_fragments) {
		destroyBody(id);
	}
}

auto Simulator::sleepingAndPublished(const VoxelNodeBinding& binding) const -> bool {
	if (not binding.published_asleep) {
		return false;
	}
	const Body* body = tryGetBody(binding.body);
	return body != nullptr && body->enabled && not body->awake && body->type == BodyType::dynamic_body;
}

void Simulator::syncEnabledState() {
	ZoneScopedN("physics::SyncEnabledState");

	for (NodeBinding& binding : m_node_bindings) {
		Body* body = tryGetBody(binding.body);
		if (not body) {
			continue;
		}

		body->enabled = binding.node.exists() && binding.node->enabled();
		if (const auto dynamic_node = binding.node.as<DynamicRigidbody>(); dynamic_node.exists()) {
			body->allow_sleep = dynamic_node->allow_sleep;
			if (not body->allow_sleep) {
				wakeBody(binding.body);
			}
		} else if (binding.node.exists()) {
			binding.node->syncWorldTransform();
			const bool position_changed =
			    glm::any(glm::greaterThan(glm::abs(body->position - binding.node->world_position), glm::vec3(1.0e-5f)));
			const bool rotation_changed = 1.0f - std::abs(glm::dot(body->rotation, binding.node->world_rotation)) > 1.0e-5f;
			if (position_changed || rotation_changed) {
				followNodeTransform(binding.body, binding.node->world_position, binding.node->world_rotation);
				body = tryGetBody(binding.body);
				if (body == nullptr) {
					continue;
				}
			} else if (body->type == BodyType::kinematic_body) {
				body->linear_velocity = glm::vec3 {0.0f};
				body->angular_velocity = glm::vec3 {0.0f};
			}
			if (const auto kinematic_node = binding.node.as<KinematicRigidbody>(); kinematic_node.exists()) {
				body->linear_velocity = kinematic_node->linear_velocity;
				body->angular_velocity = kinematic_node->angular_velocity;
			}
		}
		for (ColliderBinding& collider_binding : binding.colliders) {
			Shape* shape = tryGetShape(collider_binding.shape);
			if (not shape) {
				continue;
			}

			const bool enabled = body->enabled && collider_binding.node.exists() && collider_binding.node->enabled() &&
			                     not collider_binding.node->disabled;
			setShapeEnabled(collider_binding.shape, enabled);
		}
	}

	std::vector<toast::Box<toast::VoxelNode>> voxel_nodes_to_reregister;

	for (size_t binding_index = 0; binding_index < m_voxel_bindings.size(); ++binding_index) {
		VoxelNodeBinding& binding = m_voxel_bindings[binding_index];
		if ((m_tick_index + binding_index) % k_static_revisit != 0 && (binding.fixed_body || sleepingAndPublished(binding))) {
			continue;
		}
		Body* body = tryGetBody(binding.body);
		if (body == nullptr || not binding.node.exists()) {
			continue;
		}

		if (bodyTypeOf(binding.node->simulation_type) != body->type) {
			voxel_nodes_to_reregister.push_back(binding.node);
			continue;
		}

		if (body->type == BodyType::dynamic_body) {
			body->allow_sleep = binding.node->allow_sleep;
			if (not body->allow_sleep) {
				wakeBody(binding.body);
			}
		} else {
			binding.node->syncWorldTransform();
			const bool position_changed =
			    glm::any(glm::greaterThan(glm::abs(body->position - binding.node->world_position), glm::vec3(1.0e-5f)));
			const bool rotation_changed = 1.0f - std::abs(glm::dot(body->rotation, binding.node->world_rotation)) > 1.0e-5f;
			if (position_changed || rotation_changed) {
				followNodeTransform(binding.body, binding.node->world_position, binding.node->world_rotation);
				body = tryGetBody(binding.body);
				if (body == nullptr) {
					continue;
				}
			} else if (body->type == BodyType::kinematic_body) {
				body->linear_velocity = glm::vec3 {0.0f};
				body->angular_velocity = glm::vec3 {0.0f};
			}
			if (body->type == BodyType::kinematic_body) {
				body->linear_velocity = binding.node->linear_velocity;
				body->angular_velocity = binding.node->angular_velocity;
			}
		}

		body->enabled = binding.node->enabled();

		toast::VoxelPart* part = partOf(binding);
		if (binding.is_part && part == nullptr) {
			continue;
		}
		const uint32_t current_revision = part != nullptr ? part->revision : binding.node->revision();
		const uint64_t model = binding.node->getModel().uid().data();
		const bool own_palette = binding.node->m_palette.uid().data() != 0;
		const uint64_t palette = own_palette || model != binding.source_model || current_revision != binding.source_revision
		                             ? binding.node->paletteUid()
		                             : binding.source_palette;
		if (binding.source_revision != current_revision || binding.source_model != model || binding.source_palette != palette) {
			destroyShape(binding.shape);
			binding.shape = createVoxelShape(binding.body, *binding.node, part);
			if (part != nullptr) {
				part->shape = binding.shape;
			} else {
				binding.node->assignShape(binding.shape);
			}
			binding.source_revision = current_revision;
			binding.source_model = model;
			binding.source_palette = palette;
			{
				std::scoped_lock voxel_lock {voxelDataMutex()};
				if (part != nullptr) {
					part->retired.clear();
				} else {
					binding.node->m_retired_volumes.clear();
				}
			}
			if (body->type == BodyType::dynamic_body) {
				rebuildMassProperties(binding.body);
			}
		}

		Shape* shape = tryGetShape(binding.shape);
		if (shape == nullptr) {
			continue;
		}
		if (shape->enabled != body->enabled) {
			shape->enabled = body->enabled;
			incrementShapeRevision(binding.shape);
		}
	}

	for (toast::Box<toast::VoxelNode>& node : voxel_nodes_to_reregister) {
		if (not node.exists()) {
			continue;
		}
		unregisterVoxelNode(*node);
		registerVoxelNode(*node);
	}
}

void Simulator::wakeBody(BodyID id) {
	if (not instance) {
		return;
	}
	if (Body* body = instance->tryGetBody(id); body && body->type == BodyType::dynamic_body) {
		if (body->sleep_locked) {
			return;
		}
		instance->m_profile.bodies_woken += not body->awake;
		body->awake = true;
		body->sleep_timer = 0.0f;
	}
}

auto Simulator::sleeperIsHeldUp(BodyID id) const -> bool {
	const Body* body = tryGetBody(id);
	if (body == nullptr || body->gravity_scale == 0.0f) {
		return true;
	}
	return id.slot < m_contact_supported.size() && m_contact_supported[id.slot] != 0;
}

void Simulator::releaseSleeper(BodyID sleeper, BodyID other, const glm::vec3& normal_to_other) {
	Body* body = tryGetBody(sleeper);
	if (body == nullptr || body->awake) {
		return;
	}

	// A spring that loses its load has to move again
	const bool hovering = sleeper.slot < m_joint_hovering.size() && m_joint_hovering[sleeper.slot] != 0;
	const Body* neighbor = tryGetBody(other);
	if (neighbor == nullptr) {
		body->asleep_seconds = k_support_check_now;
		if (hovering) {
			wakeBody(sleeper);
		}
		return;
	}
	if (neighbor->type == BodyType::dynamic_body && neighbor->awake &&
	    isStill(*neighbor, k_end_looseness * sleepScale(sleeper.slot))) {
		return;
	}

	const glm::vec3 gravity = tunables().gravity;
	const float gravity_length = glm::length(gravity);
	if (not hovering && gravity_length > 1.0e-6f && glm::dot(normal_to_other, -gravity / gravity_length) > k_resting_on_normal) {
		return;
	}

	++m_profile.woken_by_contact_end;
	if (body->sleep_locked) {
		unlockSleep(sleeper);
	} else {
		wakeBody(sleeper);
	}
}

void Simulator::sleepBody(BodyID id) {
	if (not instance) {
		return;
	}
	if (Body* body = instance->tryGetBody(id); body && body->type == BodyType::dynamic_body) {
		instance->m_profile.bodies_slept += body->awake;
		if (body->awake) {
			body->asleep_seconds = 0.0f;
		}
		body->awake = false;
		body->sleep_timer = tunables().sleep_delay;
		body->linear_velocity = {};
		body->angular_velocity = {};
		body->previous_position = body->position;
		body->previous_rotation = body->rotation;
	}
}

void Simulator::wakeBodiesTouching(BodyID id) {
	for (const CachedManifold& manifold : m_cached_manifolds) {
		if (manifold.pair.a.body == id) {
			wakeBody(manifold.pair.b.body);
		} else if (manifold.pair.b.body == id) {
			wakeBody(manifold.pair.a.body);
		}
	}

	if (m_joint_count > 0) {
		for (const JointSlot& slot : m_joints) {
			if (not slot.occupied) {
				continue;
			}
			if (slot.joint.descriptor.body_a == id) {
				wakeBody(slot.joint.descriptor.body_b);
			} else if (slot.joint.descriptor.body_b == id) {
				wakeBody(slot.joint.descriptor.body_a);
			}
		}
	}
}

void Simulator::wakeBodiesTouching(ShapeID id) {
	for (const CachedManifold& manifold : m_cached_manifolds) {
		if (manifold.pair.a.shape == id) {
			wakeBody(manifold.pair.b.body);
		} else if (manifold.pair.b.shape == id) {
			wakeBody(manifold.pair.a.body);
		}
	}
}

void Simulator::markSupportedBodies() {
	ZoneScopedN("physics::MarkSupportedBodies");

	m_body_supported.assign(m_bodies.size(), 0);
	for (const Manifold& manifold : m_manifolds) {
		if (manifold.contact_count == 0) {
			continue;
		}
		m_body_supported[manifold.pair.a.body.slot] = 1;
		m_body_supported[manifold.pair.b.body.slot] = 1;
	}

	// A joint holds up what hangs from it
	const auto holds_up = [this](BodyID id) {
		const Body* body = tryGetBody(id);
		return body == nullptr || body->type != BodyType::dynamic_body || m_body_supported[id.slot] != 0;
	};
	bool changed = m_joint_count > 0;
	for (size_t pass = 0; changed && pass <= m_joint_count; ++pass) {
		changed = false;
		for (const JointSlot& slot : m_joints) {
			if (not slot.occupied) {
				continue;
			}
			const BodyID a = slot.joint.descriptor.body_a;
			const BodyID b = slot.joint.descriptor.body_b;
			const Body* body_a = tryGetBody(a);
			const Body* body_b = tryGetBody(b);
			if (body_a != nullptr && body_a->type == BodyType::dynamic_body && m_body_supported[a.slot] == 0 && holds_up(b)) {
				m_body_supported[a.slot] = 1;
				changed = true;
			}
			if (body_b != nullptr && body_b->type == BodyType::dynamic_body && m_body_supported[b.slot] == 0 && holds_up(a)) {
				m_body_supported[b.slot] = 1;
				changed = true;
			}
		}
	}
}

void Simulator::wakeJointPartners() {
	if (m_joint_count == 0) {
		return;
	}

	// A chain of joints wakes from one end to the other
	bool changed = true;
	for (size_t pass = 0; changed && pass <= m_joint_count; ++pass) {
		changed = false;
		for (const JointSlot& slot : m_joints) {
			if (not slot.occupied) {
				continue;
			}
			const Body* body_a = tryGetBody(slot.joint.descriptor.body_a);
			const Body* body_b = tryGetBody(slot.joint.descriptor.body_b);
			if (body_a == nullptr || body_b == nullptr || body_a->type != BodyType::dynamic_body ||
			    body_b->type != BodyType::dynamic_body || not body_a->enabled || not body_b->enabled ||
			    body_a->awake == body_b->awake) {
				continue;
			}
			wakeBody(body_a->awake ? slot.joint.descriptor.body_b : slot.joint.descriptor.body_a);
			changed = true;
		}
	}
}

auto Simulator::sleepScale(size_t slot) const -> float {
	return m_fragment_index.contains(static_cast<uint32_t>(slot)) ? tunables().fragment_sleep_scale : 1.0f;
}

auto Simulator::isStill(const Body& body, float scale) const -> bool {
	return isStill(body, scale, body.linear_velocity, body.angular_velocity);
}

auto Simulator::isStill(const Body& body, float scale, const glm::vec3& linear_velocity, const glm::vec3& angular_velocity) const
    -> bool {
	const float linear_limit = tunables().sleep_linear_threshold * scale;
	const float angular_limit =
	    effectiveAngularLimit(body, tunables().sleep_angular_threshold * scale, tunables().sleep_linear_threshold * scale);
	const float linear_speed_squared = glm::dot(linear_velocity, linear_velocity);
	const float angular_speed_squared = glm::dot(angular_velocity, angular_velocity);
	return std::isfinite(linear_speed_squared) && std::isfinite(angular_speed_squared) &&
	       linear_speed_squared <= linear_limit * linear_limit && angular_speed_squared <= angular_limit * angular_limit;
}

void Simulator::wakeDisturbedSleepers(float dt) {
	ZoneScopedN("physics::WakeDisturbedSleepers");

	markSupportedBodies();

	// A sleeper wakes when a body runs into it or races past and slow creeping never does
	const float gravity_speed = glm::length(tunables().gravity) * dt;
	for (const Manifold& manifold : m_manifolds) {
		const Body* a = tryGetBody(manifold.pair.a.body);
		const Body* b = tryGetBody(manifold.pair.b.body);
		if (a == nullptr || b == nullptr || a->type != BodyType::dynamic_body || b->type != BodyType::dynamic_body ||
		    a->awake == b->awake) {
			continue;
		}

		const bool a_sleeps = not a->awake;
		const Body& sleeper = a_sleeps ? *a : *b;
		const Body& mover = a_sleeps ? *b : *a;
		if (not sleeper.enabled) {
			continue;
		}

		// Gravity has just added a step of speed to a body resting on the sleeper
		const float scale = sleepScale(a_sleeps ? manifold.pair.a.body.slot : manifold.pair.b.body.slot);
		const float approach_limit =
		    (tunables().sleep_linear_threshold * scale * k_wake_approach) + (gravity_speed * mover.gravity_scale);
		float approach = 0.0f;
		const size_t contact_count = std::min<size_t>(manifold.contact_count, manifold.contacts.size());
		for (size_t index = 0; index < contact_count; ++index) {
			const glm::vec3& point = manifold.contacts[index].position;
			const glm::vec3 relative =
			    velocityAtPoint(*b, point - b->worldCenterOfMass()) - velocityAtPoint(*a, point - a->worldCenterOfMass());
			approach = std::max(approach, -glm::dot(relative, manifold.normal));
		}
		const bool approaching = approach > approach_limit;
		if (approaching || not isStill(mover, k_wake_racing * scale)) {
			++(approaching ? m_profile.woken_by_approach : m_profile.woken_by_racing);
			wakeBody(a_sleeps ? manifold.pair.a.body : manifold.pair.b.body);
		}
	}
}

void Simulator::unlockDisturbedFragments() {
	ZoneScopedN("physics::UnlockDisturbedFragments");

	// A moving neighbor may be taking the support away
	const float limit = tunables().sleep_linear_threshold * tunables().sleep_linear_threshold * tunables().force_sleep_slack;
	const auto disturbs = [limit](const Body& mover, const Body& sleeper) {
		return sleeper.sleep_locked && mover.type != BodyType::static_body &&
		       (mover.type == BodyType::kinematic_body || mover.awake) &&
		       glm::dot(mover.linear_velocity, mover.linear_velocity) > limit;
	};

	for (const Manifold& manifold : m_manifolds) {
		const Body* a = tryGetBody(manifold.pair.a.body);
		const Body* b = tryGetBody(manifold.pair.b.body);
		if (a == nullptr || b == nullptr) {
			continue;
		}
		if (disturbs(*a, *b)) {
			unlockSleep(manifold.pair.b.body);
		} else if (disturbs(*b, *a)) {
			unlockSleep(manifold.pair.a.body);
		}
	}
}

void Simulator::setBodyTransform(BodyID body, const glm::vec3& position, const glm::quat& rotation) {
	if (instance == nullptr) {
		return;
	}
	if (not onSimulatorThread()) {
		request([body, position, rotation] { setBodyTransform(body, position, rotation); });
		return;
	}
	runPendingRequests();
	instance->setTransform(body, position, rotation);
}

void Simulator::setBodyLayers(BodyID body, LayerFilter layers) {
	if (instance == nullptr) {
		return;
	}
	if (not onSimulatorThread()) {
		request([body, layers] { setBodyLayers(body, layers); });
		return;
	}
	runPendingRequests();
	if (not instance->mainThreadMutationAllowed()) {
		return;
	}
	Body* stored = instance->tryGetBody(body);
	if (stored == nullptr) {
		return;
	}
	stored->layers = layers;
	// something it ignored until now may be resting on it
	wakeBody(body);
	instance->wakeBodiesTouching(body);
}

auto Simulator::setBodyLinearVelocity(BodyID body, const glm::vec3& velocity) -> bool {
	if (instance == nullptr) {
		return false;
	}
	if (not onSimulatorThread()) {
		request([body, velocity] { setBodyLinearVelocity(body, velocity); });
		return true;
	}
	runPendingRequests();
	return instance->setLinearVelocity(body, velocity);
}

void Simulator::setBodyEnabled(BodyID body, bool enabled) {
	ZoneScopedN("physics::SetBodyEnabled");
	ZoneValue(static_cast<uint64_t>(body.slot));

	if (not instance) {
		return;
	}
	if (not onSimulatorThread()) {
		request([body, enabled] { setBodyEnabled(body, enabled); });
		return;
	}
	runPendingRequests();
	if (not instance->mainThreadMutationAllowed()) {
		return;
	}
	if (Body* value = instance->tryGetBody(body)) {
		value->enabled = enabled;
		if (enabled) {
			wakeBody(body);
		}
	}
}

void Simulator::setShapeEnabled(ShapeID shape, bool enabled) {
	ZoneScopedN("physics::SetShapeEnabled");
	ZoneValue(static_cast<uint64_t>(shape.slot));

	if (not instance) {
		return;
	}
	if (not onSimulatorThread()) {
		request([shape, enabled] { setShapeEnabled(shape, enabled); });
		return;
	}
	runPendingRequests();
	if (not instance->mainThreadMutationAllowed()) {
		return;
	}
	if (Shape* value = instance->tryGetShape(shape)) {
		if (value->enabled != enabled) {
			if (enabled) {
				wakeBody(value->owner);
			} else if (
			    const Body* owner = instance->tryGetBody(value->owner); owner != nullptr && owner->type != BodyType::dynamic_body
			) {
				instance->wakeBodiesTouching(shape);
			}
			value->enabled = enabled;
			instance->incrementShapeRevision(shape);
		}
	}
}

void Simulator::publishTransforms() {
	ZoneScopedN("physics::PublishTransforms");
	ZoneValue(static_cast<uint64_t>(m_node_bindings.size()));

	{
		ZoneScopedN("physics::PublishRigidbodies");
		for (auto binding = m_node_bindings.begin(); binding != m_node_bindings.end();) {
			if (not publishTransform(*binding)) {
				destroyBody(binding->body);
				binding = m_node_bindings.erase(binding);
				invalidateBodyOwners();
				continue;
			}
			++binding;
		}
	}

	m_mass_dirty_nodes.clear();
	{
		ZoneScopedN("physics::PublishVoxelBindings");
		ZoneValue(static_cast<uint64_t>(m_voxel_bindings.size()));
		for (auto binding = m_voxel_bindings.begin(); binding != m_voxel_bindings.end();) {
			const bool revisit_later = (m_tick_index + static_cast<size_t>(binding - m_voxel_bindings.begin())) % k_static_revisit != 0;
			if (revisit_later && (binding->fixed_body || sleepingAndPublished(*binding))) {
				++binding;
				continue;
			}
			if (not publishVoxelTransform(*binding)) {
				destroyBody(binding->body);
				binding = m_voxel_bindings.erase(binding);
				invalidateBodyOwners();
				continue;
			}
			++binding;
		}
	}

	{
		ZoneScopedN("physics::SumVoxelMass");
		ZoneValue(static_cast<uint64_t>(m_mass_dirty_nodes.size()));
		for (toast::VoxelNode* node : m_mass_dirty_nodes) {
			float total = 0.0f;
			for (const toast::VoxelPart& part : node->m_parts) {
				total += part.mass;
			}
			node->mass = total;
		}
	}
}

auto Simulator::publishTransform(NodeBinding& binding) -> bool {
	Body* body = tryGetBody(binding.body);
	if (not binding.node.exists() || not body) {
		return false;
	}

	const bool moved = body->type == BodyType::dynamic_body || (body->type == BodyType::kinematic_body && isMovingKinematic(*body));
	const Rigidbody& node = *binding.node;
	const bool pose_changed = body->position != binding.published_position || body->rotation != binding.published_rotation ||
	                          node.world_position != binding.published_position ||
	                          node.world_rotation != binding.published_rotation;
	if (body->enabled && moved && pose_changed) {
		binding.node->applyPhysicsTransform(body->position, body->rotation);
		binding.published_position = body->position;
		binding.published_rotation = body->rotation;
	}
	if (binding.dynamic.exists()) {
		DynamicRigidbody& dynamic_node = *binding.dynamic;
		if (body->awake || dynamic_node.awake) {
			dynamic_node.publishPhysicsState(body->awake, body->linear_velocity, body->angular_velocity);
		}
	}
	return true;
}

auto Simulator::publishVoxelTransform(VoxelNodeBinding& binding) -> bool {
	Body* body = tryGetBody(binding.body);
	if (not binding.node.exists() || not body) {
		return false;
	}

	toast::VoxelPart* part = partOf(binding);
	if (binding.is_part && part == nullptr) {
		return true;
	}
	if (part != nullptr) {
		binding.part_hint = static_cast<uint32_t>(part - binding.node->m_parts.data());
	}

	if (body->type == BodyType::dynamic_body) {
		if (part == nullptr) {
			if (body->enabled) {
				binding.node->applyPhysicsTransform(body->position, body->rotation);
			}
			binding.node->publishPhysicsState(body->awake, body->linear_velocity, body->angular_velocity);
		} else {
			// The parts fall on their own
			if (body->enabled) {
				part->has_pose = true;
				part->pose_position = body->position;
				part->pose_rotation = body->rotation;
			}
			if (binding.node->m_parts.front().key == part->key) {
				binding.node->publishPhysicsState(body->awake, body->linear_velocity, body->angular_velocity);
			}
		}
	} else if (body->type == BodyType::kinematic_body && part == nullptr && body->enabled && isMovingKinematic(*body)) {
		// The integrator moved it so the node follows
		binding.node->applyPhysicsTransform(body->position, body->rotation);
	}

	if (const Shape* shape = tryGetShape(binding.shape); shape != nullptr && shape->type == ShapeType::voxel) {
		if (const VoxelShapeData* voxel_data = tryGetVoxelData(shape->voxel.data); voxel_data != nullptr) {
			const float mass = voxel::resolveMass(voxel_data->moments);
			if (part == nullptr) {
				binding.node->mass = mass;
			} else {
				part->mass = mass;
				// publishTransforms sums the parts once per node after every binding is published
				toast::VoxelNode* node = &*binding.node;
				if (m_mass_dirty_nodes.empty() || m_mass_dirty_nodes.back() != node) {
					m_mass_dirty_nodes.push_back(node);
				}
			}
		}
	}
	binding.published_asleep = body->type == BodyType::dynamic_body && body->enabled && not body->awake;
	return true;
}

auto Simulator::partOf(const VoxelNodeBinding& binding) -> toast::VoxelPart* {
	if (not binding.is_part || not binding.node.exists()) {
		return nullptr;
	}
	auto& parts = const_cast<toast::VoxelNode&>(*binding.node).m_parts;
	if (binding.part_hint < parts.size() && parts[binding.part_hint].key == binding.part_key) {
		return &parts[binding.part_hint];
	}
	const auto found = std::ranges::find(parts, binding.part_key, &toast::VoxelPart::key);
	return found != parts.end() ? &*found : nullptr;
}

void Simulator::recordVoxelDamage(ShapeID shape, uint32_t count, glm::vec3 index_sum) {
	const auto binding = std::ranges::find(m_voxel_bindings, shape, &VoxelNodeBinding::shape);
	if (binding == m_voxel_bindings.end() || not binding->node.exists()) {
		return;
	}
	const toast::VoxelPart* part = partOf(*binding);
	binding->node->recordDamage(count, index_sum, part != nullptr ? part->origin : binding->node->voxelOrigin());
}

void Simulator::noteVoxelShapeEmptied(ShapeID shape) {
	toast::VoxelNode* node = voxelNodeFor(shape);
	if (node == nullptr) {
		return;
	}
	for (const toast::VoxelPart& part : node->m_parts) {
		if (part.volume != nullptr && part.volume->solidVoxelCount() > 0) {
			return;
		}
	}
	node->m_pending_events.emptied = true;
	node->queueEvents();
}

namespace {
inline constexpr uint64_t k_max_render_record_bricks = 1u << 22u;
}

void Simulator::publishVoxelRenderRecords() {
	ZoneScopedN("physics::PublishVoxelRenderRecords");

	std::scoped_lock voxel_lock {voxelDataMutex()};
	m_voxel_render_records.clear();

	for (const uint32_t index : ownedVoxelShapes()) {
		const ShapeSlot& slot = m_shapes[index];
		if (not slot.occupied || slot.shape.type != ShapeType::voxel) {
			continue;
		}

		const VoxelShapeData* data = tryGetVoxelData(slot.shape.voxel.data);
		const Body* body = tryGetBody(slot.shape.owner);
		if (data == nullptr || body == nullptr) {
			continue;
		}
		if (data->owned_volume == nullptr) {
			continue;
		}

		const glm::uvec3 record_dims = data->volume->brickDims();
		const uint64_t record_bricks =
		    static_cast<uint64_t>(record_dims.x) * static_cast<uint64_t>(record_dims.y) * static_cast<uint64_t>(record_dims.z);
		if (record_bricks == 0 || record_bricks > k_max_render_record_bricks) {
			TOAST_ERROR(
			    "Physics",
			    "Voxel shape {} reports {} x {} x {} bricks, refusing to publish it for rendering",
			    index,
			    record_dims.x,
			    record_dims.y,
			    record_dims.z
			);
			continue;
		}

		const glm::mat4 body_transform = glm::translate(glm::mat4(1.0f), body->position) * glm::mat4_cast(body->rotation);
		const glm::mat4 local_transform =
		    glm::translate(glm::mat4(1.0f), slot.shape.voxel.local_center) * glm::mat4_cast(slot.shape.voxel.local_rotation);

		m_voxel_render_records.push_back(
		    VoxelRenderRecord {
		      .shape = ShapeID {.slot = static_cast<uint32_t>(index), .generation = slot.generation},
		      .body = slot.shape.owner,
		      .volume = data->volume,
		      .palette = &data->palette,
		      .transform = body_transform * local_transform,
		      .revision = data->surface_revision,
		      .fragment_origin = data->fragment_origin,
		      .awake = body->awake,
		      .world_bounds = worldShapeBounds(*body, slot.shape),
		}
		);
	}

	ZoneValue(static_cast<uint64_t>(m_voxel_render_records.size()));
}

auto Simulator::voxelFragmentRecords() -> std::span<const VoxelRenderRecord> {
	return instance != nullptr ? std::span<const VoxelRenderRecord> {instance->m_voxel_render_records}
	                           : std::span<const VoxelRenderRecord> {};
}

auto Simulator::stepProfile() -> const PhysicsStepProfile& {
	static const PhysicsStepProfile empty;
	return instance != nullptr ? instance->m_published_profile : empty;
}

#if defined(TOAST_DEV_TOOLS)
auto Simulator::copyDebugSnapshot(PhysicsDebugSnapshot& out) -> bool {
	if (instance == nullptr) {
		return false;
	}
	std::scoped_lock lock {instance->m_debug_mutex};
	if (!instance->m_debug_captured) {
		return false;
	}
	out = instance->m_debug_snapshot;
	return true;
}

namespace {

auto packDebugBody(std::optional<BodyID> id) -> uint64_t {
	return id ? (static_cast<uint64_t>(id->slot) << 32) | id->generation : std::numeric_limits<uint64_t>::max();
}

auto unpackDebugBody(uint64_t packed) -> std::optional<BodyID> {
	if (packed == std::numeric_limits<uint64_t>::max()) {
		return std::nullopt;
	}
	return BodyID {.slot = static_cast<uint32_t>(packed >> 32), .generation = static_cast<uint32_t>(packed)};
}

}

void Simulator::setDebugSelectedIsland(std::optional<BodyID> sort_key) {
	if (instance != nullptr) {
		instance->m_debug_selected_island.store(packDebugBody(sort_key), std::memory_order_relaxed);
	}
}

auto Simulator::debugSelectedIsland() -> std::optional<BodyID> {
	return instance != nullptr ? unpackDebugBody(instance->m_debug_selected_island.load(std::memory_order_relaxed)) : std::nullopt;
}

void Simulator::setDebugSelectedBody(std::optional<BodyID> body) {
	if (instance != nullptr) {
		instance->m_debug_selected_body.store(packDebugBody(body), std::memory_order_relaxed);
	}
}

auto Simulator::debugSelectedBody() -> std::optional<BodyID> {
	return instance != nullptr ? unpackDebugBody(instance->m_debug_selected_body.load(std::memory_order_relaxed)) : std::nullopt;
}
#endif

void Simulator::recordTickBurst(size_t steps, bool time_budget_reached) {
	if (instance != nullptr) {
		instance->m_published_profile.ticks_this_frame = steps;
		instance->m_published_profile.ticks_capped_by_time_budget = time_budget_reached;
	}
}

void Simulator::recordInterpolationAlpha(double alpha) {
	if (instance != nullptr) {
		instance->m_interpolation_alpha = static_cast<float>(std::clamp(alpha, 0.0, 1.0));
	}
}

auto Simulator::interpolationAlpha() -> float {
	return instance != nullptr ? instance->m_interpolation_alpha : 1.0f;
}

auto Simulator::renderPoseDelta(BodyID id) -> glm::mat4 {
	if (instance == nullptr) {
		return {1.0f};
	}
	const Body* body = instance->tryGetBody(id);
	if (body == nullptr || body->type != BodyType::dynamic_body || not body->enabled || not body->awake) {
		return {1.0f};
	}

	const float alpha = instance->m_interpolation_alpha;
	const glm::quat blended_rotation = glm::normalize(glm::slerp(body->previous_rotation, body->rotation, alpha));
	const glm::vec3 blended_position = glm::mix(body->previous_position, body->position, alpha);

	// Blended pose times the inverse tick pose so it composes onto any transform built from the tick pose
	const glm::quat delta_rotation = blended_rotation * glm::conjugate(body->rotation);
	const glm::vec3 delta_position = blended_position - delta_rotation * body->position;
	return glm::translate(glm::mat4(1.0f), delta_position) * glm::mat4_cast(delta_rotation);
}

auto Simulator::renderPoseDelta(const toast::VoxelNode& node) -> glm::mat4 {
	return renderPoseDelta(node.bodyID());
}

auto Simulator::renderPoseDelta(const toast::VoxelPart& part) -> glm::mat4 {
	return renderPoseDelta(part.body);
}

auto Simulator::renderPoseDeltaFor(const toast::Node& node) -> glm::mat4 {
	if (instance == nullptr) {
		return {1.0f};
	}
	for (toast::Box<toast::Node> parent = const_cast<toast::Node&>(node).parent(); parent.exists(); parent = parent->parent()) {
		if (const BodyID id = instance->renderDriverBody(*parent); instance->valid(id)) {
			return renderPoseDelta(id);
		}
	}
	return glm::mat4(1.0f);
}

void Simulator::syncRenderPoses() {
	if (instance != nullptr) {
		runPendingRequests();
		instance->rebuildRenderPoseLookup();
		if (instance->m_query_snapshot_dirty.load(std::memory_order_relaxed)) {
			instance->publishQuerySnapshot();
		}
	}
}

auto Simulator::renderDriverBody(const toast::Node& node) const -> BodyID {
	BodyID id;
	if (const auto* voxel = reflect_cast<toast::VoxelNode>(const_cast<toast::Node*>(&node)); voxel != nullptr) {
		if (voxel->usesParts()) {
			return {};
		}
		id = voxel->bodyID();
	} else if (const auto* rigidbody = reflect_cast<Rigidbody>(const_cast<toast::Node*>(&node)); rigidbody != nullptr) {
		id = rigidbody->bodyID();
	} else {
		return {};
	}
	const Body* body = tryGetBody(id);
	return body != nullptr && body->type == BodyType::dynamic_body ? id : BodyID {};
}

void Simulator::rebuildRenderPoseLookup() {
	ZoneScopedN("physics::RebuildRenderPoseLookup");

	std::vector<std::pair<const toast::Node*, BodyID>>& drivers = m_render_pose_drivers;
	drivers.clear();
	const auto add_driver = [&](const toast::Node& node, BodyID id) {
		const Body* body = tryGetBody(id);
		if (body != nullptr && body->type == BodyType::dynamic_body && body->enabled && body->awake &&
		    (body->position != body->previous_position || body->rotation != body->previous_rotation) && not node.children().empty()) {
			drivers.emplace_back(&node, id);
		}
	};
	for (const NodeBinding& binding : m_node_bindings) {
		if (binding.node.exists()) {
			add_driver(*binding.node, binding.body);
		}
	}
	for (const VoxelNodeBinding& binding : m_voxel_bindings) {
		if (binding.node.exists() && not binding.is_part) {
			add_driver(*binding.node, binding.body);
		}
	}
	ZoneValue(static_cast<uint64_t>(drivers.size()));

	// Parents sync before children and a nested driver keeps its own subtree
	const auto follow = [this](this auto&& self, const toast::Node& parent) -> void {
		for (const toast::Box<toast::Node>& child : parent.children()) {
			if (not child.exists() || valid(renderDriverBody(*child))) {
				continue;
			}
			if (const auto child_3d = child.as<toast::Node3D>(); child_3d.exists()) {
				child_3d->syncTransform();
			}
			self(*child);
		}
	};
	for (const auto& [node, id] : drivers) {
		follow(*node);
	}
}

auto Simulator::velocityAtPoint(const Body& body, const glm::vec3& r) -> glm::vec3 {
	return body.linear_velocity + glm::cross(body.angular_velocity, r);
}

auto Simulator::effectiveMassAlong(
    const Body& body_a, const Body& body_b, const glm::vec3& r_a, const glm::vec3& r_b, const glm::vec3& direction
) -> std::optional<float> {
	const bool a_moves = movable(body_a);
	const bool b_moves = movable(body_b);
	glm::vec3 angular_a = a_moves ? body_a.inverse_inertia_world * glm::cross(r_a, direction) : glm::vec3 {0.0f};
	glm::vec3 angular_b = b_moves ? body_b.inverse_inertia_world * glm::cross(r_b, direction) : glm::vec3 {0.0f};
	float denominator = (a_moves ? body_a.inverse_mass : 0.0f) + (b_moves ? body_b.inverse_mass : 0.0f) +
	                    glm::dot(direction, glm::cross(angular_a, r_a) + glm::cross(angular_b, r_b));

	if (not std::isfinite(denominator) || denominator <= 1.0e-8f) {
		return std::nullopt;
	}

	return 1.0f / denominator;
}

void Simulator::applyImpulse(Body& body_a, Body& body_b, const glm::vec3& r_a, const glm::vec3& r_b, const glm::vec3& impulse) {
	if (movable(body_a)) {
		body_a.linear_velocity -= impulse * body_a.inverse_mass;
		body_a.angular_velocity -= body_a.inverse_inertia_world * glm::cross(r_a, impulse);
	}
	if (movable(body_b)) {
		body_b.linear_velocity += impulse * body_b.inverse_mass;
		body_b.angular_velocity += body_b.inverse_inertia_world * glm::cross(r_b, impulse);
	}
}

// No ZoneScoped below this runs hundreds of thousands of times a tick and the push costs more than the math
auto Simulator::solveNormal(Constraint& constraint, Body& body_a, Body& body_b) -> bool {
	glm::vec3 relative_velocity = velocityAtPoint(body_b, constraint.r_b) - velocityAtPoint(body_a, constraint.r_a);
	float normal_speed = glm::dot(relative_velocity, constraint.normal);
	if (not std::isfinite(normal_speed)) {
		return false;
	}

	if (constraint.closing_speed > 0.0f && constraint.restitution_bias > 0.0f && normal_speed < -constraint.closing_speed) {
		constraint.closing_speed = 0.0f;
	}
	const float target_speed = constraint.closing_speed > 0.0f ? -constraint.closing_speed : constraint.restitution_bias;
	float impulse_delta = (target_speed - normal_speed) * constraint.normal_mass;
	float old_impulse = constraint.accumulated_normal_impulse;
	constraint.accumulated_normal_impulse = std::max(0.0f, old_impulse + impulse_delta);
	float applied_impulse = constraint.accumulated_normal_impulse - old_impulse;
	applyImpulse(body_a, body_b, constraint.r_a, constraint.r_b, constraint.normal * applied_impulse);

	return true;
}

auto Simulator::solveFriction(Constraint& constraint, Body& body_a, Body& body_b) -> bool {
	if (constraint.tangent_mass_1 <= 0.0f && constraint.tangent_mass_2 <= 0.0f) {
		return true;
	}

	// recalcualte because the normal impulse changed velocity
	const glm::vec3 relative_velocity = velocityAtPoint(body_b, constraint.r_b) - velocityAtPoint(body_a, constraint.r_a);
	const float speed_1 = glm::dot(relative_velocity, constraint.tangent_1);
	const float speed_2 = glm::dot(relative_velocity, constraint.tangent_2);
	if (not std::isfinite(speed_1) || not std::isfinite(speed_2)) {
		return false;
	}

	const glm::vec2 old_impulse = constraint.accumulated_tangent_impulse;
	glm::vec2 proposed_impulse =
	    old_impulse + glm::vec2 {-speed_1 * constraint.tangent_mass_1, -speed_2 * constraint.tangent_mass_2};

	const float static_limit = constraint.static_friction * constraint.accumulated_normal_impulse;
	const float length_sq = glm::dot(proposed_impulse, proposed_impulse);
	if (length_sq > static_limit * static_limit) {
		// slipping keeps the direction but drops to kinetic
		const float dynamic_limit = constraint.dynamic_friction * constraint.accumulated_normal_impulse;
		proposed_impulse *= dynamic_limit / std::sqrt(length_sq);
	}

	constraint.accumulated_tangent_impulse = proposed_impulse;
	const glm::vec2 applied_impulse = proposed_impulse - old_impulse;
	applyImpulse(
	    body_a,
	    body_b,
	    constraint.r_a,
	    constraint.r_b,
	    constraint.tangent_1 * applied_impulse.x + constraint.tangent_2 * applied_impulse.y
	);

	return true;
}

auto Simulator::angularMassAround(const Body& body_a, const Body& body_b, const glm::vec3& axis) -> float {
	float inverse_mass = 0.0f;
	if (movable(body_a)) {
		inverse_mass += glm::dot(axis, body_a.inverse_inertia_world * axis);
	}
	if (movable(body_b)) {
		inverse_mass += glm::dot(axis, body_b.inverse_inertia_world * axis);
	}
	return std::isfinite(inverse_mass) && inverse_mass > 1.0e-8f ? 1.0f / inverse_mass : 0.0f;
}

void Simulator::applyAngularImpulse(Body& body_a, Body& body_b, const glm::vec3& impulse) {
	if (movable(body_a)) {
		body_a.angular_velocity -= body_a.inverse_inertia_world * impulse;
	}
	if (movable(body_b)) {
		body_b.angular_velocity += body_b.inverse_inertia_world * impulse;
	}
}

auto Simulator::solveRolling(Constraint& constraint, Body& body_a, Body& body_b) -> bool {
	// only turning matters here and a body that cannot move does not turn either
	const glm::vec3 angular_a = movable(body_a) ? body_a.angular_velocity : glm::vec3 {0.0f};
	const glm::vec3 angular_b = movable(body_b) ? body_b.angular_velocity : glm::vec3 {0.0f};
	const glm::vec3 relative = angular_b - angular_a;
	const float roll_1 = glm::dot(relative, constraint.tangent_1);
	const float roll_2 = glm::dot(relative, constraint.tangent_2);
	const float spin = glm::dot(relative, constraint.normal);
	if (not std::isfinite(roll_1) || not std::isfinite(roll_2) || not std::isfinite(spin)) {
		return false;
	}

	// rolling is limited to a disc like friction so it resists every rolling direction the same
	const glm::vec2 old_roll = constraint.accumulated_rolling_impulse;
	glm::vec2 roll = old_roll + glm::vec2 {-roll_1 * constraint.rolling_mass_1, -roll_2 * constraint.rolling_mass_2};
	const float roll_limit = constraint.rolling_friction * constraint.accumulated_normal_impulse;
	const float roll_length_sq = glm::dot(roll, roll);
	if (roll_length_sq > roll_limit * roll_limit) {
		roll *= roll_limit / std::sqrt(roll_length_sq);
	}
	constraint.accumulated_rolling_impulse = roll;
	const glm::vec2 applied_roll = roll - old_roll;

	// spin is a single axis so a segment is enough
	const float old_spin = constraint.accumulated_spin_impulse;
	const float spin_limit = constraint.spin_friction * constraint.accumulated_normal_impulse;
	const float new_spin = std::clamp(old_spin - (spin * constraint.spin_mass), -spin_limit, spin_limit);
	constraint.accumulated_spin_impulse = new_spin;

	applyAngularImpulse(
	    body_a,
	    body_b,
	    constraint.tangent_1 * applied_roll.x + constraint.tangent_2 * applied_roll.y + constraint.normal * (new_spin - old_spin)
	);

	return true;
}

auto Simulator::correctPositions(std::span<const size_t> manifold_indices) -> size_t {
	ZoneScopedN("physics::CorrectPositions");
	ZoneValue(static_cast<uint64_t>(manifold_indices.size()));
	size_t correction_count = 0;

	if (m_position_shift.size() < m_bodies.size()) {
		m_position_shift.resize(m_bodies.size(), glm::vec3(0.0f));
	}
	std::vector<uint32_t> touched;

	const uint32_t passes = std::max(tunables().position_iterations, 1u);
	for (uint32_t pass = 0; pass < passes; ++pass) {
		for (const size_t manifold_index : manifold_indices) {
			const Manifold& manifold = m_manifolds[manifold_index];
			if (not shouldSolve(manifold)) {
				continue;
			}

			auto* body_a = tryGetBody(manifold.pair.a.body);
			auto* body_b = tryGetBody(manifold.pair.b.body);

			if (not body_a or not body_b) {
				continue;
			}

			float deepest_penetration = 0.0f;
			const size_t contact_count = std::min<size_t>(manifold.contact_count, manifold.contacts.size());
			for (size_t contact_index = 0; contact_index < contact_count; ++contact_index) {
				float penetration = manifold.contacts[contact_index].penetration;
				if (std::isfinite(penetration) && penetration >= 0.0f) {
					deepest_penetration = std::max(deepest_penetration, penetration);
				}
			}

			float inv_mass = (movable(*body_a) ? body_a->inverse_mass : 0.0f) + (movable(*body_b) ? body_b->inverse_mass : 0.0f);
			if (not std::isfinite(inv_mass) || inv_mass <= 1.0e-8f) {
				// both bodies are static
				continue;
			}

			const glm::vec3 shift_a = m_position_shift[manifold.pair.a.body.slot];
			const glm::vec3 shift_b = m_position_shift[manifold.pair.b.body.slot];
			deepest_penetration -= glm::dot(shift_b - shift_a, manifold.normal);

			// ignore tiny overlaps to prevent jitter
			float excess_penetration = std::max(deepest_penetration - tunables().penetration_slop, 0.0f);
			if (excess_penetration == 0.0f) {
				continue;
			}

			float correction_distance = std::min(tunables().correction_beta * excess_penetration, tunables().max_correction);
			glm::vec3 correction = manifold.normal * (correction_distance / inv_mass);

			if (movable(*body_a)) {
				body_a->position -= correction * body_a->inverse_mass;
				m_position_shift[manifold.pair.a.body.slot] -= correction * body_a->inverse_mass;
				touched.push_back(manifold.pair.a.body.slot);
			}
			if (movable(*body_b)) {
				body_b->position += correction * body_b->inverse_mass;
				m_position_shift[manifold.pair.b.body.slot] += correction * body_b->inverse_mass;
				touched.push_back(manifold.pair.b.body.slot);
			}
			if (pass == 0) {
				++correction_count;
			}
		}
	}

	for (const uint32_t slot : touched) {
		m_position_shift[slot] = glm::vec3(0.0f);
	}
	return correction_count;
}

auto Simulator::shouldSolve(const Manifold& manifold) const -> bool {
	const Body* body_a = tryGetBody(manifold.pair.a.body);
	const Body* body_b = tryGetBody(manifold.pair.b.body);
	if (not body_a || not body_b) {
		return false;
	}

	const bool a_is_active = body_a->type == BodyType::dynamic_body && body_a->enabled && body_a->awake;
	const bool b_is_active = body_b->type == BodyType::dynamic_body && body_b->enabled && body_b->awake;
	return a_is_active || b_is_active;
}

auto Simulator::pairNeedsNarrowPhase(CollisionWorldView world, const BroadPhasePair& pair) const -> bool {
	const Body* body_a = world.body(pair.a.body);
	const Body* body_b = world.body(pair.b.body);
	const bool a_is_active = body_a && body_a->type == BodyType::dynamic_body && body_a->enabled && body_a->awake;
	const bool b_is_active = body_b && body_b->type == BodyType::dynamic_body && body_b->enabled && body_b->awake;
	return a_is_active || b_is_active;
}

namespace {

constexpr float k_persistent_tolerance = 0.01f * voxel::k_voxel_size;
constexpr uint64_t k_persistent_max_age = 4;

[[nodiscard]]
auto persistentKey(const BroadPhasePair& pair) -> uint64_t {
	return (static_cast<uint64_t>(pair.a.shape.slot) << 32) | pair.b.shape.slot;
}

}

auto Simulator::persistentContactKey(CollisionWorldView world, const BroadPhasePair& pair) const
    -> std::optional<PersistentContacts> {
	const Shape* shape_a = world.shape(pair.a.shape);
	const Shape* shape_b = world.shape(pair.b.shape);
	const Body* body_a = world.body(pair.a.body);
	const Body* body_b = world.body(pair.b.body);
	if (shape_a == nullptr || shape_b == nullptr || body_a == nullptr || body_b == nullptr ||
	    (shape_a->type != ShapeType::voxel && shape_b->type != ShapeType::voxel)) {
		return std::nullopt;
	}

	const auto content = [this](const Shape& shape) -> uint64_t {
		if (shape.type != ShapeType::voxel) {
			return 0;
		}
		const VoxelShapeData* data = tryGetVoxelDataConst(shape.voxel.data);
		if (data == nullptr || data->volume == nullptr) {
			return 0;
		}
		// A carve changes the surface without bumping the shape revision
		return (data->volume->id() * 0x9E3779B97F4A7C15ull) ^ (static_cast<uint64_t>(data->volume->revision()) << 32) ^
		       data->surface_revision;
	};

	const glm::quat inverse_a = glm::conjugate(body_a->rotation);
	return PersistentContacts {
	  .pair = pair,
	  .revision_a = shapeRevision(pair.a.shape),
	  .revision_b = shapeRevision(pair.b.shape),
	  .content_a = content(*shape_a),
	  .content_b = content(*shape_b),
	  .relative_position = inverse_a * (body_b->position - body_a->position),
	  .relative_rotation = inverse_a * body_b->rotation,
	  .lever = body_b->extent_radius + glm::length(body_b->local_center_of_mass),
	};
}

auto Simulator::reusePersistentContacts(CollisionWorldView world, const BroadPhasePair& pair, std::vector<Manifold>& out)
    -> bool {
	const auto found = m_persistent_contacts.find(persistentKey(pair));
	if (found == m_persistent_contacts.end()) {
		return false;
	}
	PersistentContacts& kept = found->second;
	if (kept.pair != pair || kept.manifolds.empty() || m_tick_index - kept.found_tick >= k_persistent_max_age) {
		return false;
	}
	const auto substepped = [this](BodyID body) {
		return body.slot < m_joint_substepped.size() && m_joint_substepped[body.slot] != 0;
	};
	if (substepped(pair.a.body) || substepped(pair.b.body)) {
		return false;
	}
	const std::optional<PersistentContacts> now = persistentContactKey(world, pair);
	if (not now || now->revision_a != kept.revision_a || now->revision_b != kept.revision_b || now->content_a != kept.content_a ||
	    now->content_b != kept.content_b) {
		return false;
	}

	const glm::quat turn = now->relative_rotation * glm::conjugate(kept.relative_rotation);
	const float angle = 2.0f * glm::length(glm::vec3(turn.x, turn.y, turn.z));
	const float moved = glm::length(now->relative_position - kept.relative_position) + (angle * kept.lever);
	if (not(moved <= k_persistent_tolerance)) {
		return false;
	}

	const Body& body_a = *world.body(pair.a.body);
	const Body& body_b = *world.body(pair.b.body);
	for (size_t index = 0; index < kept.manifolds.size(); ++index) {
		const Manifold& local = kept.manifolds[index];
		Manifold manifold = local;
		manifold.normal = body_a.rotation * local.normal;
		manifold.contact_count = 0;
		for (size_t contact = 0; contact < local.contact_count; ++contact) {
			const glm::vec3 on_a = body_a.position + (body_a.rotation * local.contacts[contact].position);
			const glm::vec3 on_b = body_b.position + (body_b.rotation * kept.points_b[index][contact]);
			const float penetration = local.contacts[contact].penetration - glm::dot(on_b - on_a, manifold.normal);
			if (penetration < 0.0f) {
				continue;
			}
			ContactPoint& point = manifold.contacts[manifold.contact_count++];
			point = local.contacts[contact];
			point.position = (on_a + on_b) * 0.5f;
			point.penetration = penetration;
		}
		if (manifold.contact_count > 0) {
			out.push_back(manifold);
		}
	}
	kept.used_tick = m_tick_index;
	return true;
}

void Simulator::storePersistentContacts(
    CollisionWorldView world, std::span<const BroadPhasePair> searched, std::span<const Manifold> found
) {
	ZoneScopedN("physics::StorePersistentContacts");
	const auto substepped = [this](BodyID body) {
		return body.slot < m_joint_substepped.size() && m_joint_substepped[body.slot] != 0;
	};
	for (const BroadPhasePair& pair : searched) {
		const auto first = std::ranges::lower_bound(found, pair, {}, &Manifold::pair);
		if (first == found.end() || first->pair != pair || substepped(pair.a.body) || substepped(pair.b.body)) {
			continue;
		}
		std::optional<PersistentContacts> key = persistentContactKey(world, pair);
		if (not key) {
			continue;
		}
		const Body& body_a = *world.body(pair.a.body);
		const Body& body_b = *world.body(pair.b.body);
		const glm::quat inverse_a = glm::conjugate(body_a.rotation);
		const glm::quat inverse_b = glm::conjugate(body_b.rotation);

		PersistentContacts& entry = m_persistent_contacts[persistentKey(pair)];
		std::vector<Manifold> manifolds = std::move(entry.manifolds);
		std::vector<std::array<glm::vec3, 4>> points_b = std::move(entry.points_b);
		manifolds.clear();
		points_b.clear();
		entry = std::move(*key);
		for (auto manifold = first; manifold != found.end() && manifold->pair == pair; ++manifold) {
			Manifold local = *manifold;
			local.normal = inverse_a * manifold->normal;
			std::array<glm::vec3, 4> on_b {};
			for (size_t contact = 0; contact < manifold->contact_count; ++contact) {
				const glm::vec3 world_point = manifold->contacts[contact].position;
				local.contacts[contact].position = inverse_a * (world_point - body_a.position);
				on_b[contact] = inverse_b * (world_point - body_b.position);
			}
			manifolds.push_back(local);
			points_b.push_back(on_b);
		}
		entry.manifolds = std::move(manifolds);
		entry.points_b = std::move(points_b);
		entry.found_tick = m_tick_index;
		entry.used_tick = m_tick_index;
	}

	std::erase_if(m_persistent_contacts, [this](const auto& kept) { return kept.second.used_tick + 1 < m_tick_index; });
}

auto Simulator::generateManifoldsAsync(CollisionWorldView world, std::span<const BroadPhasePair> candidates)
    -> std::vector<Manifold> {
	ZoneScopedN("physics::NarrowPhase");

	std::vector<BroadPhasePair> active_candidates;
	active_candidates.reserve(candidates.size());
	for (const BroadPhasePair& pair : candidates) {
		if (pairNeedsNarrowPhase(world, pair)) {
			active_candidates.emplace_back(pair);
		} else {
			++m_profile.sleeping_pairs_skipped;
		}
	}

	std::vector<Manifold> reused;
	{
		ZoneScopedN("physics::ReuseContacts");
		const size_t before = active_candidates.size();
		if (tunables().reuse_contacts) {
			std::erase_if(active_candidates, [&](const BroadPhasePair& pair) { return reusePersistentContacts(world, pair, reused); });
		}
		m_profile.reused_contact_pairs = before - active_candidates.size();
		ZoneValue(static_cast<uint64_t>(m_profile.reused_contact_pairs));
	}
	std::vector<BroadPhasePair> searched = active_candidates;

	// Pulled out before per-chunk dispatch so one big box-voxel pair never serializes behind a chunk
	struct SplitPair {
		BroadPhasePair pair;
		BoxVoxelPairView view;
		AABB local_bounds;
	};

	std::vector<SplitPair> split_pairs;
	size_t box_voxel_max_estimated_voxels = 0;
	float box_voxel_max_extent_meters = 0.0f;
	std::erase_if(active_candidates, [&](const BroadPhasePair& pair) {
		const auto view = resolveBoxVoxelPair(world, pair);
		if (not view) {
			return false;
		}
		const BoxVoxelSplitInfo split_info = classifyBoxVoxelSplit(*view);
		if (split_info.estimated_voxels > box_voxel_max_estimated_voxels) {
			box_voxel_max_estimated_voxels = split_info.estimated_voxels;
			const glm::vec3 extent = split_info.local_bounds.max - split_info.local_bounds.min;
			box_voxel_max_extent_meters = std::max({extent.x, extent.y, extent.z});
		}
		if (split_info.estimated_voxels < tunables().box_voxel_split_min_voxels) {
			return false;
		}
		split_pairs.push_back({.pair = pair, .view = *view, .local_bounds = split_info.local_bounds});
		return true;
	});
	m_profile.box_voxel_max_estimated_voxels = box_voxel_max_estimated_voxels;
	m_profile.box_voxel_max_extent_meters = box_voxel_max_extent_meters;

	// Same idea, same reasoning, for a voxel-voxel pair whose probe search region is big enough
	struct SplitPairVV {
		BroadPhasePair pair;
		VoxelVoxelPairView view;
		AABB probe_search_bounds;
	};

	std::vector<SplitPairVV> split_pairs_vv;
	size_t voxel_voxel_max_estimated_voxels = 0;
	size_t voxel_voxel_resolved_pairs = 0;
	size_t voxel_voxel_nondegenerate_pairs = 0;
	std::erase_if(active_candidates, [&](const BroadPhasePair& pair) {
		const auto view = resolveVoxelVoxelPair(world, pair);
		if (not view) {
			return false;
		}
		++voxel_voxel_resolved_pairs;

		const auto split_info = classifyVoxelVoxelSplit(*view);
		if (not split_info) {
			// Probe and reference bounds do not actually overlap not a bug just not this pair
			return false;
		}
		++voxel_voxel_nondegenerate_pairs;

		voxel_voxel_max_estimated_voxels = std::max<size_t>(voxel_voxel_max_estimated_voxels, split_info->estimated_voxels);
		if (split_info->estimated_voxels < tunables().voxel_voxel_split_min_voxels) {
			return false;
		}
		split_pairs_vv.push_back({.pair = pair, .view = *view, .probe_search_bounds = split_info->probe_search_bounds});
		return true;
	});
	m_profile.voxel_voxel_resolved_pairs = voxel_voxel_resolved_pairs;
	m_profile.voxel_voxel_nondegenerate_pairs = voxel_voxel_nondegenerate_pairs;
	m_profile.voxel_voxel_max_estimated_voxels = voxel_voxel_max_estimated_voxels;

	const size_t minimum_candidates_per_job = tunables().min_candidates_per_job;
	const size_t worker_count = std::max(toast::ThreadPool::workerCount(), static_cast<size_t>(1));
	// Every job pulls chunks off one shared cursor so the jobs finish together however uneven the pairs are
	const size_t job_count =
	    active_candidates.empty()
	        ? 0
	        : std::min(worker_count, std::max(active_candidates.size() / minimum_candidates_per_job, size_t {1}));
	constexpr size_t k_pairs_per_chunk = 2;

	const bool time_pairs = tunables().time_narrow_pairs;
	std::atomic<size_t> pair_cursor {0};
	std::vector<std::future<ManifoldQueue>> futures;
	futures.reserve(job_count);

	for (size_t job_index = 0; job_index < job_count; ++job_index) {
		futures.emplace_back(toast::ThreadPool::push([this, world, &active_candidates, &pair_cursor, time_pairs] {
			ZoneScopedN("physics::NarrowPhaseBatch");    // NOLINT
			return m_narrow_phase.generateManifoldsShared(world, active_candidates, time_pairs, pair_cursor, k_pairs_per_chunk);
		}));
	}

	// Pushed flat from this thread never nested, ThreadPool has no work stealing so a nested wait can deadlock
	const size_t region_count = std::max<size_t>(tunables().voxel_pair_split_regions, 1);
	std::vector<std::vector<std::future<VoxelPairPartial>>> split_futures;
	split_futures.reserve(split_pairs.size());
	for (const SplitPair& split : split_pairs) {
		const std::vector<AABB> regions = splitVoxelRegions(split.local_bounds, region_count);
		std::vector<std::future<VoxelPairPartial>> region_futures;
		region_futures.reserve(regions.size());
		for (const AABB& region : regions) {
			const BoxVoxelPairView view = split.view;
			region_futures.emplace_back(toast::ThreadPool::push([view, region] {
				ZoneScopedN("physics::BoxVoxelRegion");    // NOLINT
				return collideBoxVoxelRegion(view, region);
			}));
		}
		split_futures.emplace_back(std::move(region_futures));
	}

	std::vector<std::vector<std::future<VoxelPairPartial>>> split_futures_vv;
	split_futures_vv.reserve(split_pairs_vv.size());
	for (const SplitPairVV& split : split_pairs_vv) {
		const std::vector<AABB> regions = splitVoxelRegions(split.probe_search_bounds, region_count);
		std::vector<std::future<VoxelPairPartial>> region_futures;
		region_futures.reserve(regions.size());
		for (const AABB& region : regions) {
			const VoxelVoxelPairView view = split.view;
			region_futures.emplace_back(toast::ThreadPool::push([view, region] {
				ZoneScopedN("physics::VoxelVoxelRegion");    // NOLINT
				return collideVoxelVoxelRegion(view, region);
			}));
		}
		split_futures_vv.emplace_back(std::move(region_futures));
	}

	m_profile.narrow_jobs = futures.size();
	for (const auto& region_futures : split_futures) {
		m_profile.narrow_jobs += region_futures.size();
	}
	for (const auto& region_futures : split_futures_vv) {
		m_profile.narrow_jobs += region_futures.size();
	}
	m_profile.narrow_candidates = active_candidates.size() + split_pairs.size() + split_pairs_vv.size();
	m_profile.box_voxel_split_pairs = split_pairs.size();
	m_profile.voxel_voxel_split_pairs = split_pairs_vv.size();

	std::vector<Manifold> merged;
	merged.reserve(active_candidates.size() + split_pairs.size() + split_pairs_vv.size());

	const auto fold_queue = [&](ManifoldQueue&& queue) {
		m_profile.narrow_collisions += queue.collision_count;
		m_profile.rejected_manifolds += queue.rejected_manifold_count;
		m_profile.contact_points += queue.contact_count;
		for (size_t type = 0; type < queue.pair_candidates.size(); ++type) {
			m_profile.narrow_pair_candidates[type] += queue.pair_candidates[type];
			m_profile.narrow_pair_time_ms[type] += queue.pair_time_ms[type];
		}
		merged.insert_range(merged.end(), std::move(queue.manifolds));
	};

	{
		ZoneScopedNC("physics::NarrowPhaseAwait", 0x202020);
		for (auto& future : futures) {
			fold_queue(future.get());
		}
	}

	{
		ZoneScopedNC("physics::BoxVoxelSplitAwait", 0x202020);
		std::vector<VoxelPairPartial> partials;
		std::vector<Manifold> pair_manifolds;
		for (size_t split_index = 0; split_index < split_pairs.size(); ++split_index) {
			const SplitPair& split = split_pairs[split_index];
			const auto split_start = std::chrono::steady_clock::now();

			partials.clear();
			partials.reserve(split_futures[split_index].size());
			for (auto& future : split_futures[split_index]) {
				partials.push_back(future.get());
			}

			pair_manifolds.clear();
			mergeBoxVoxelPartials(split.pair, split.view, partials, pair_manifolds);

			ManifoldQueue queue;
			m_narrow_phase.accumulate(pair_manifolds, world, queue);
			m_profile.narrow_collisions += queue.collision_count;
			m_profile.rejected_manifolds += queue.rejected_manifold_count;
			m_profile.contact_points += queue.contact_count;
			++m_profile.narrow_pair_candidates[static_cast<size_t>(NarrowPhasePairType::box_voxel)];
			if (time_pairs) {
				m_profile.narrow_pair_time_ms[static_cast<size_t>(NarrowPhasePairType::box_voxel)] +=
				    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - split_start).count();
			}
			merged.insert_range(merged.end(), std::move(queue.manifolds));
		}
	}

	{
		ZoneScopedNC("physics::VoxelVoxelSplitAwait", 0x202020);
		std::vector<VoxelPairPartial> partials;
		std::vector<Manifold> pair_manifolds;
		for (size_t split_index = 0; split_index < split_pairs_vv.size(); ++split_index) {
			const SplitPairVV& split = split_pairs_vv[split_index];
			const auto split_start = std::chrono::steady_clock::now();

			partials.clear();
			partials.reserve(split_futures_vv[split_index].size());
			for (auto& future : split_futures_vv[split_index]) {
				partials.push_back(future.get());
			}

			pair_manifolds.clear();
			mergeVoxelVoxelPartials(split.pair, split.view, partials, pair_manifolds);

			ManifoldQueue queue;
			m_narrow_phase.accumulate(pair_manifolds, world, queue);
			m_profile.narrow_collisions += queue.collision_count;
			m_profile.rejected_manifolds += queue.rejected_manifold_count;
			m_profile.contact_points += queue.contact_count;
			++m_profile.narrow_pair_candidates[static_cast<size_t>(NarrowPhasePairType::voxel_voxel)];
			if (time_pairs) {
				m_profile.narrow_pair_time_ms[static_cast<size_t>(NarrowPhasePairType::voxel_voxel)] +=
				    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - split_start).count();
			}
			merged.insert_range(merged.end(), std::move(queue.manifolds));
		}
	}

	{
		ZoneScopedN("physics::SortManifolds");
		ZoneValue(static_cast<uint64_t>(merged.size()));
		std::ranges::sort(merged, [](const Manifold& lhs, const Manifold& rhs) { return lhs < rhs; });
	}

	for (const SplitPair& split : split_pairs) {
		searched.push_back(split.pair);
	}
	for (const SplitPairVV& split : split_pairs_vv) {
		searched.push_back(split.pair);
	}
	if (tunables().reuse_contacts) {
		storePersistentContacts(world, searched, merged);
	} else {
		m_persistent_contacts.clear();
	}

	if (not reused.empty()) {
		const auto fresh_end = static_cast<std::ptrdiff_t>(merged.size());
		std::ranges::sort(reused, [](const Manifold& lhs, const Manifold& rhs) { return lhs < rhs; });
		merged.insert_range(merged.end(), std::move(reused));
		std::inplace_merge(merged.begin(), merged.begin() + fresh_end, merged.end(), [](const Manifold& lhs, const Manifold& rhs) {
			return lhs < rhs;
		});
	}

	return merged;
}

void Simulator::updateSleeping(float dt) {
	ZoneScopedN("physics::UpdateSleeping");
	if (not std::isfinite(dt) || dt <= 0.0f) {
		return;
	}

	const glm::vec3 gravity = tunables().gravity;
	const float gravity_length = glm::length(gravity);
	m_contact_supported.assign(m_bodies.size(), gravity_length > 1.0e-6f ? 0 : 1);
	if (gravity_length > 1.0e-6f) {
		const glm::vec3 up = -gravity / gravity_length;
		for (const CachedManifold& cached : m_cached_manifolds) {
			if (cached.contact_count == 0 || tryGetBody(cached.pair.a.body) == nullptr || tryGetBody(cached.pair.b.body) == nullptr) {
				continue;
			}
			const float along = glm::dot(cached.normal, up);
			if (along < -k_support_normal) {
				m_contact_supported[cached.pair.a.body.slot] = 1;
			} else if (along > k_support_normal) {
				m_contact_supported[cached.pair.b.body.slot] = 1;
			}
		}

		const auto holds_up = [this](BodyID id) {
			const Body* body = tryGetBody(id);
			return body == nullptr || body->type != BodyType::dynamic_body || m_contact_supported[id.slot] != 0;
		};
		bool changed = m_joint_count > 0;
		for (size_t pass = 0; changed && pass <= m_joint_count; ++pass) {
			changed = false;
			for (const JointSlot& slot : m_joints) {
				if (not slot.occupied) {
					continue;
				}
				for (const auto& [end, other] : {
				       std::pair {slot.joint.descriptor.body_a, slot.joint.descriptor.body_b},
				       std::pair {slot.joint.descriptor.body_b, slot.joint.descriptor.body_a}
				}) {
					const Body* body = tryGetBody(end);
					if (body != nullptr && body->type == BodyType::dynamic_body && m_contact_supported[end.slot] == 0 && holds_up(other)) {
						m_contact_supported[end.slot] = 1;
						changed = true;
					}
				}
			}
		}
	}

	m_sleep_ready.assign(m_bodies.size(), 0);
	m_sleep_moving.assign(m_bodies.size(), 0);
	for (size_t index = 0; index < m_bodies.size(); ++index) {
		BodySlot& slot = m_bodies[index];
		Body& body = slot.body;
		if (not slot.occupied || not body.enabled || body.type != BodyType::dynamic_body) {
			continue;
		}

		const BodyID id {.slot = static_cast<uint32_t>(index), .generation = slot.generation};
		if (not body.allow_sleep) {
			wakeBody(id);
			continue;
		}

		if (not body.awake) {
			body.asleep_seconds += dt;
			if (body.asleep_seconds >= supportCheckPeriod(index)) {
				body.asleep_seconds = 0.0f;
				if (not sleeperIsHeldUp(id)) {
					++m_profile.woken_by_support_loss;
					if (body.sleep_locked) {
						unlockSleep(id);
					} else {
						wakeBody(id);
					}
				}
			}
			continue;
		}

		if (body.start_asleep) {
			body.start_asleep = false;
			if (sleeperIsHeldUp(id)) {
				sleepBody(id);
				continue;
			}
		}

		bool still = false;
		if (index < m_joint_substepped.size() && m_joint_substepped[index] != 0) {
			// Gravity lands on the first substep so a body held up by a spring ends every step with leftover speed at rest
			const glm::vec3 previous_center = body.previous_position + (body.previous_rotation * body.local_center_of_mass);
			const glm::quat turn = body.rotation * glm::conjugate(body.previous_rotation);
			still = isStill(
			    body,
			    sleepScale(index),
			    (body.worldCenterOfMass() - previous_center) / dt,
			    glm::vec3(turn.x, turn.y, turn.z) * (2.0f / dt)
			);
		} else {
			still = isStill(body, sleepScale(index));
		}
		if (still && body.sleep_timer > 0.0f &&
		    driftSince(body, body.sleep_anchor_center, body.sleep_anchor_rotation) > tunables().sleep_drift) {
			body.sleep_timer = 0.0f;
			still = false;
		}
		if (still) {
			if (body.sleep_timer <= 0.0f) {
				body.sleep_anchor_center = body.worldCenterOfMass();
				body.sleep_anchor_rotation = body.rotation;
			}
			body.sleep_timer = std::min(body.sleep_timer + dt, tunables().sleep_delay);
		} else {
			body.sleep_timer = std::max(body.sleep_timer - (dt * k_sleep_decay), 0.0f);
			m_sleep_moving[index] = 1;
		}

		// Nothing touching means falling or about to so only a body in contact may sleep
		const bool supported = body.gravity_scale == 0.0f || (index < m_body_supported.size() && m_body_supported[index] != 0);
		m_sleep_ready[index] = body.awake && supported && body.sleep_timer >= tunables().sleep_delay ? 1 : 0;
	}

	// A body waits while a body touching it still moves so a calm pile never hangs on one restless piece
	m_sleep_blocked.assign(m_bodies.size(), 0);
	for (const Manifold& manifold : m_manifolds) {
		const size_t a = manifold.pair.a.body.slot;
		const size_t b = manifold.pair.b.body.slot;
		if (m_sleep_moving[b] != 0) {
			m_sleep_blocked[a] = 1;
		}
		if (m_sleep_moving[a] != 0) {
			m_sleep_blocked[b] = 1;
		}
	}

	if (m_joint_count > 0) {
		// Bodies in a joint sleep only when everyone is ready
		std::vector<size_t> parents(m_bodies.size());
		std::iota(parents.begin(), parents.end(), size_t {0});
		const auto find_root = [&parents](size_t index) {
			while (parents[index] != index) {
				parents[index] = parents[parents[index]];
				index = parents[index];
			}
			return index;
		};
		const auto jointed_dynamic = [this](const JointSlot& slot) {
			const Body* body_a = tryGetBody(slot.joint.descriptor.body_a);
			const Body* body_b = tryGetBody(slot.joint.descriptor.body_b);
			return slot.occupied && body_a != nullptr && body_b != nullptr && body_a->type == BodyType::dynamic_body &&
			       body_b->type == BodyType::dynamic_body;
		};

		for (const JointSlot& slot : m_joints) {
			if (jointed_dynamic(slot)) {
				parents[find_root(slot.joint.descriptor.body_a.slot)] = find_root(slot.joint.descriptor.body_b.slot);
			}
		}

		std::vector<uint8_t> group_ready(m_bodies.size(), 1);
		const auto vote = [&](BodyID id) {
			const Body* body = tryGetBody(id);
			if (body != nullptr && body->enabled && body->awake && (m_sleep_ready[id.slot] == 0 || m_sleep_blocked[id.slot] != 0)) {
				group_ready[find_root(id.slot)] = 0;
			}
		};
		for (const JointSlot& slot : m_joints) {
			if (jointed_dynamic(slot)) {
				vote(slot.joint.descriptor.body_a);
				vote(slot.joint.descriptor.body_b);
			}
		}
		for (const JointSlot& slot : m_joints) {
			if (jointed_dynamic(slot) && group_ready[find_root(slot.joint.descriptor.body_a.slot)] == 0) {
				m_sleep_ready[slot.joint.descriptor.body_a.slot] = 0;
				m_sleep_ready[slot.joint.descriptor.body_b.slot] = 0;
			}
		}
	}

	for (size_t index = 0; index < m_bodies.size(); ++index) {
		if (m_sleep_ready[index] != 0 && m_sleep_blocked[index] == 0) {
			sleepBody(BodyID {.slot = static_cast<uint32_t>(index), .generation = m_bodies[index].generation});
		}
	}
}

void Simulator::updateCache(std::span<const Manifold> manifolds) {
	ZoneScopedN("physics::UpdateContactCache");
	ZoneValue(static_cast<uint64_t>(manifolds.size()));

	std::vector<CachedManifold>& next_cache = m_cached_manifolds_next;
	next_cache.clear();
	next_cache.reserve(manifolds.size());

	const bool send_begin = event::hasSubscribers<event::ContactBegin>();
	const bool send_persist = event::hasSubscribers<event::ContactPersist>();
	const bool send_end = event::hasSubscribers<event::ContactEnd>();
	const auto contact_end = [&](const BroadPhasePair& pair) {
		++m_profile.contact_ends;
		queueContactNotice(pair, false);
		if (send_end) {
			event::send<event::ContactEnd>(pair);
		}
	};

	for (const Manifold& manifold : manifolds) {
		const uint32_t revision_a = shapeRevision(manifold.pair.a.shape);
		const uint32_t revision_b = shapeRevision(manifold.pair.b.shape);
		const CachedManifoldKey key {.pair = manifold.pair, .normal_index = manifold.normal_index};
		const auto old_manifold = std::lower_bound(
		    m_cached_manifolds.begin(), m_cached_manifolds.end(), key, [](const CachedManifold& cached, CachedManifoldKey candidate) {
			    return cachedManifoldLess(cached, candidate);
		    }
		);
		const bool found_old = old_manifold != m_cached_manifolds.end() && cachedManifoldMatches(*old_manifold, key);
		const bool revisions_match =
		    found_old && old_manifold->shape_a_revision == revision_a && old_manifold->shape_b_revision == revision_b;

		if (revisions_match) {
			++m_profile.contact_persists;
			if (send_persist) {
				event::send<event::ContactPersist>(manifold);
			}
		} else {
			if (found_old) {
				contact_end(old_manifold->pair);
			}
			++m_profile.contact_begins;
			queueContactNotice(manifold.pair, true);
			if (send_begin) {
				event::send<event::ContactBegin>(manifold);
			}
		}

		CachedManifold next_manifold {
		  .pair = manifold.pair,
		  .normal = manifold.normal,
		  .normal_index = manifold.normal_index,
		  .shape_a_revision = revision_a,
		  .shape_b_revision = revision_b,
		  .contact_count = static_cast<uint8_t>(std::min<size_t>(manifold.contact_count, manifold.contacts.size())),
		};

		for (size_t contact_index = 0; contact_index < next_manifold.contact_count; ++contact_index) {
			const ContactPoint& current_contact = manifold.contacts[contact_index];
			CachedContact& next_contact = next_manifold.contacts[contact_index];
			next_contact.feature_a = current_contact.feature_a;
			next_contact.feature_b = current_contact.feature_b;

			if (not revisions_match) {
				++m_profile.cold_cached_contacts;
				continue;
			}

			const std::span<const CachedContact> old_contacts(old_manifold->contacts.data(), old_manifold->contact_count);
			const auto old_contact = std::ranges::find_if(old_contacts, [&current_contact](const CachedContact& cached) {
				return cached.feature_a == current_contact.feature_a && cached.feature_b == current_contact.feature_b;
			});
			if (old_contact != old_contacts.end()) {
				++m_profile.reused_cached_contacts;
				next_contact.normal_impulse = old_contact->normal_impulse;
				next_contact.tangent_impulse = old_contact->tangent_impulse;
			} else {
				++m_profile.cold_cached_contacts;
			}
		}

		next_cache.emplace_back(next_manifold);
	}

	const auto fresh_end = static_cast<std::ptrdiff_t>(next_cache.size());
	for (const CachedManifold& cached : m_cached_manifolds) {
		const CachedManifoldKey key {.pair = cached.pair, .normal_index = cached.normal_index};
		const auto current =
		    std::lower_bound(manifolds.begin(), manifolds.end(), key, [](const Manifold& manifold, CachedManifoldKey candidate) {
			    return manifold.pair < candidate.pair ||
					       (manifold.pair == candidate.pair && manifold.normal_index < candidate.normal_index);
		    });
		const bool still_colliding =
		    current != manifolds.end() && current->pair == cached.pair && current->normal_index == cached.normal_index;
		if (still_colliding) {
			continue;
		}

		const Body* body_a = tryGetBody(cached.pair.a.body);
		const Body* body_b = tryGetBody(cached.pair.b.body);
		const bool a_active = body_a && body_a->type == BodyType::dynamic_body && body_a->enabled && body_a->awake;
		const bool b_active = body_b && body_b->type == BodyType::dynamic_body && body_b->enabled && body_b->awake;
		if (body_a && body_b && not a_active && not b_active) {
			next_cache.emplace_back(cached);
			continue;
		}

		releaseSleeper(cached.pair.a.body, cached.pair.b.body, cached.normal);
		releaseSleeper(cached.pair.b.body, cached.pair.a.body, -cached.normal);
		contact_end(cached.pair);
	}

	std::inplace_merge(
	    next_cache.begin(),
	    next_cache.begin() + fresh_end,
	    next_cache.end(),
	    [](const CachedManifold& lhs, const CachedManifold& rhs) { return cachedManifoldLess(lhs, rhs); }
	);
	m_cached_manifolds.swap(next_cache);
	ZoneValue(static_cast<uint64_t>(m_cached_manifolds.size()));
}

void Simulator::invalidateBodyOwners() {
	m_body_owners.clear();
	m_body_owners_dirty = true;
}

auto Simulator::ownerOf(BodyID body) -> const BodyOwner* {
	if (m_body_owners_dirty) {
		ZoneScopedN("physics::RebuildBodyOwners");
		m_body_owners_dirty = false;
		m_body_owners.assign(m_bodies.size(), BodyOwner {});
		// Voxel first so a rigidbody binding wins like nodeFor
		for (const VoxelNodeBinding& binding : m_voxel_bindings) {
			if (binding.body.slot < m_body_owners.size()) {
				m_body_owners[binding.body.slot] = BodyOwner {.body = binding.body, .voxel = binding.node};
			}
		}
		for (const NodeBinding& binding : m_node_bindings) {
			if (binding.body.slot < m_body_owners.size()) {
				m_body_owners[binding.body.slot] = BodyOwner {.body = binding.body, .rigidbody = binding.node};
			}
		}
	}
	if (body.slot >= m_body_owners.size() || m_body_owners[body.slot].body != body) {
		return nullptr;
	}
	return &m_body_owners[body.slot];
}

void Simulator::queueContactNotice(const BroadPhasePair& pair, bool begin) {
	const auto node_of = [](const BodyOwner* owner) -> toast::Box<toast::Node> {
		if (owner == nullptr) {
			return {};
		}
		return owner->rigidbody.exists() ? toast::Box<toast::Node>(owner->rigidbody) : toast::Box<toast::Node>(owner->voxel);
	};
	const BodyOwner* owner_a = ownerOf(pair.a.body);
	const BodyOwner* owner_b = ownerOf(pair.b.body);
	toast::Box<toast::Node> node_a = node_of(owner_a);
	toast::Box<toast::Node> node_b = node_of(owner_b);
	if (node_a.exists() && node_a == node_b) {
		return;
	}

	if (node_a.exists()) {
		m_contact_notices.push_back(
		    ContactNotice {
		      .rigidbody = owner_a->rigidbody,
		      .voxel = owner_a->voxel,
		      .other_body = pair.b.body,
		      .other_node = node_b,
		      .begin = begin,
		    }
		);
	}
	if (node_b.exists()) {
		m_contact_notices.push_back(
		    ContactNotice {
		      .rigidbody = owner_b->rigidbody,
		      .voxel = owner_b->voxel,
		      .other_body = pair.a.body,
		      .other_node = std::move(node_a),
		      .begin = begin,
		    }
		);
	}
}

void Simulator::flushContactNotices() {
	if (m_contact_notices.empty()) {
		return;
	}
	ZoneScopedN("physics::FlushContactNotices");
	ZoneValue(static_cast<uint64_t>(m_contact_notices.size()));
	event::send<ContactNoticeBatch>(std::exchange(m_contact_notices, {}));
}

void Simulator::deliverContactNotices(std::span<ContactNotice> notices) {
	ZoneScopedN("physics::DeliverContactNotices");
	ZoneValue(static_cast<uint64_t>(notices.size()));
	const auto listening = [](const toast::Node& node, bool registered) {
		return registered && (node.owner() == nullptr || node.owner()->receivesEvents());
	};
	for (ContactNotice& notice : notices) {
		if (notice.rigidbody.exists()) {
			Rigidbody& node = *notice.rigidbody;
			if (not listening(node, node.m_registration_requested)) {
				continue;
			}
			if (notice.begin) {
				node.handleContactBegin(notice.other_body, notice.other_node);
			} else {
				node.handleContactEnd(notice.other_body);
			}
		} else if (notice.voxel.exists()) {
			toast::VoxelNode& node = *notice.voxel;
			if (not listening(node, node.m_registration_requested)) {
				continue;
			}
			if (notice.begin) {
				node.handleContactBegin(notice.other_body, notice.other_node);
			} else {
				node.handleContactEnd(notice.other_body);
			}
		}
	}
}

void Simulator::integrate(float dt) {
	ZoneScopedN("physics::IntegrateBodies");
	ZoneValue(static_cast<uint64_t>(m_bodies.size()));
	if (not mainThreadMutationAllowed()) {
		return;
	}

	if (not std::isfinite(dt) or dt <= 0.0f) {
		return;
	}

	const glm::vec3 gravity = tunables().gravity;
	const glm::vec3 wind = Simulator::wind();
	const float air_density = tunables().air_density;
	const float shelter_distance = tunables().wind_shelter_distance;
	const bool shelter_checks = shelter_distance > 0.0f && air_density > 0.0f && glm::dot(wind, wind) > 1.0e-12f;
	const glm::vec3 upwind = shelter_checks ? -glm::normalize(wind) : glm::vec3 {0.0f};
	std::vector<uint32_t>& moving = m_integrate_work;
	moving.clear();
	for (size_t index = 0; index < m_bodies.size(); ++index) {
		BodySlot& slot = m_bodies[index];
		if (not slot.occupied || not slot.body.enabled) {
			continue;
		}
		Body& body = slot.body;
		if (body.type == BodyType::dynamic_body && not body.awake) {
			body.linear_velocity = glm::vec3 {0.0f};
			body.angular_velocity = glm::vec3 {0.0f};
			continue;
		}
		if (body.type == BodyType::static_body) {
			body.previous_position = body.position;
			body.previous_rotation = body.rotation;
			continue;
		}
		moving.push_back(static_cast<uint32_t>(index));
	}

	const auto integrate_range =
	    [this, &moving, gravity, wind, air_density, shelter_checks, shelter_distance, upwind, dt](size_t begin, size_t end) {
		    for (size_t cursor = begin; cursor < end; ++cursor) {
			    const uint32_t index = moving[cursor];
			    BodySlot& slot = m_bodies[index];
			    auto body_id = BodyID {.slot = index, .generation = slot.generation};
			    // Anything with solid geometry nearby stops the wind
			    const bool sheltered = shelter_checks && slot.body.type == BodyType::dynamic_body && slot.body.awake &&
					                       slot.body.drag_coefficient > 0.0f &&
					                       windBlocked(slot.body.worldCenterOfMass(), upwind, shelter_distance, body_id);
			    integrateBody(body_id, slot.body, gravity, air_density, sheltered ? glm::vec3 {0.0f} : wind, dt);
		    }
	    };

	const size_t minimum_bodies_per_job = std::max<size_t>(tunables().min_bodies_per_job, 1);
	const size_t worker_count = std::max(toast::ThreadPool::workerCount(), static_cast<size_t>(1));
	const size_t maximum_job_count = worker_count * 3;
	const size_t job_count =
	    moving.empty() ? 0 : std::min(maximum_job_count, std::max(moving.size() / minimum_bodies_per_job, size_t {1}));

	if (job_count <= 1) {
		// Not enough bodies this tick to be worth a thread pool round trip
		integrate_range(0, moving.size());
	} else {
		PhaseScope worker_phase {*this, SimulationPhase::mutation, SimulationPhase::worker_execution};

		std::vector<std::future<void>> futures;
		futures.reserve(job_count);
		for (size_t job_index = 0; job_index < job_count; ++job_index) {
			const size_t begin = job_index * moving.size() / job_count;
			const size_t end = (job_index + 1) * moving.size() / job_count;
			futures.emplace_back(toast::ThreadPool::push([&integrate_range, begin, end] {
				ZoneScopedN("physics::IntegrateBodiesBatch");    // NOLINT
				integrate_range(begin, end);
			}));
		}
		for (auto& future : futures) {
			future.get();
		}
	}

	limitTunnelingOfFastBodies(moving);
}

void Simulator::integrateBody(
    BodyID id, Body& body, const glm::vec3& gravity, float air_density, const glm::vec3& wind, float dt
) {
	if (not body.enabled) {
		return;
	}

	if (body.type == BodyType::dynamic_body && body.awake == false) {
		body.linear_velocity = glm::vec3 {0.0f};
		body.angular_velocity = glm::vec3 {0.0f};
		return;
	}

	// preserve the previous pose for interpolation
	body.previous_position = body.position;
	body.previous_rotation = body.rotation;

	if (body.type == BodyType::kinematic_body) {
		// Kinematic bodies just follow the velocity they were given with no gravity, drag or damping
		if (not isMovingKinematic(body)) {
			return;
		}
		const glm::vec3 center = body.worldCenterOfMass() + body.linear_velocity * dt;
		const glm::quat spin {0.0f, body.angular_velocity.x, body.angular_velocity.y, body.angular_velocity.z};
		const glm::quat next = body.rotation + ((0.5f * dt) * (spin * body.rotation));
		const float length_squared = glm::dot(next, next);
		if (std::isfinite(length_squared) && length_squared > 1.0e-10f) {
			body.rotation = glm::normalize(next);
		}
		body.position = center - body.rotation * body.local_center_of_mass;
		return;
	}

	if (body.type != BodyType::dynamic_body) {
		return;
	}

	// linear integration
	body.linear_velocity += gravity * body.gravity_scale * dt;

	// drag
	if (air_density > 0.0f && body.drag_coefficient > 0.0f) {
		glm::vec3 rel_wind = body.linear_velocity - wind;
		float speed = glm::length(rel_wind);
		if (speed > 1.0e-6) {
			glm::vec3 local_dir = glm::conjugate(body.rotation) * (rel_wind / speed);
			float area = body.drag_area_base + glm::dot(body.drag_area_axis, glm::abs(local_dir));
			float k = 0.5f * air_density * body.drag_coefficient * area * body.inverse_mass;
			body.linear_velocity = wind + rel_wind / (1.0f + (k * speed * dt));
		}

		float spin = glm::length(body.angular_velocity);
		if (spin > 1.0e-6) {
			glm::vec3 axis = body.angular_velocity / spin;
			float inverse_inertia_about_axis = glm::dot(axis, body.inverse_inertia_world * axis);
			float area = body.drag_area_base + ((body.drag_area_axis.x + body.drag_area_axis.y + body.drag_area_axis.z) / 3.0f);
			float r3 = body.extent_radius * body.extent_radius * body.extent_radius;
			float k_spin = 0.5f * air_density * body.drag_coefficient * 0.4f * area * r3 * inverse_inertia_about_axis;
			body.angular_velocity /= (1.0f + (k_spin * spin * dt));
		}
	}

	body.linear_velocity *= std::exp(-body.linear_damping * dt);
	body.angular_velocity *= std::exp(-body.angular_damping * dt);

	// locks
	if (body.lock_position.x) {
		body.linear_velocity.x = 0.0f;
	}
	if (body.lock_position.y) {
		body.linear_velocity.y = 0.0f;
	}
	if (body.lock_position.z) {
		body.linear_velocity.z = 0.0f;
	}
	const glm::vec3 center_of_mass = body.worldCenterOfMass() + body.linear_velocity * dt;

	if (body.lock_rotation.x) {
		body.angular_velocity.x = 0.0f;
	}
	if (body.lock_rotation.y) {
		body.angular_velocity.y = 0.0f;
	}
	if (body.lock_rotation.z) {
		body.angular_velocity.z = 0.0f;
	}
	glm::quat omega_q = {0.0f, body.angular_velocity.x, body.angular_velocity.y, body.angular_velocity.z};
	glm::quat rotation_derivative = 0.5f * omega_q * body.rotation;
	glm::quat next_rotation = body.rotation + rotation_derivative * dt;
	float length_sq = glm::dot(next_rotation, next_rotation);
	if (std::isfinite(length_sq) && length_sq > 1.0e-10f) {
		body.rotation = glm::normalize(next_rotation);
	} else {
		TOAST_WARN("Physics", "Body {} has an invalid orientation", id.slot);
		body.angular_velocity = {};
	}
	body.position = center_of_mass - body.rotation * body.local_center_of_mass;
	// update the inertia matrix after rotating
	glm::mat3 rot_matrix = glm::mat3_cast(body.rotation);
	body.inverse_inertia_world = rot_matrix * body.inverse_inertia_local * glm::transpose(rot_matrix);
}

void Simulator::callTick() {
	TOAST_ASSERT(instance, "Physics", "Simulator instance is null; cannot tick");
	instance->tick();
}

void Simulator::bindToThisThread() noexcept {
	const std::thread::id self = std::this_thread::get_id();
	if (g_simulator_thread.load(std::memory_order_relaxed) != self) {
		g_simulator_thread.store(self, std::memory_order_release);
	}
}

auto Simulator::onSimulatorThread() noexcept -> bool {
	const std::thread::id bound = g_simulator_thread.load(std::memory_order_acquire);
	return bound == std::thread::id {} || bound == std::this_thread::get_id();
}

auto Simulator::pendingRequests() noexcept -> size_t {
	return requests().pending.load(std::memory_order_acquire);
}

void Simulator::request(std::move_only_function<void()> work) {
	Requests& all = requests();
	std::scoped_lock lock(all.mutex);
	all.queue.push_back(std::move(work));
	all.pending.fetch_add(1, std::memory_order_release);
}

void Simulator::runPendingRequests() {
	Requests& all = requests();
	// A request that asks the simulator for something itself comes back here, and must not start over
	if (all.pending.load(std::memory_order_acquire) == 0 || all.running || not onSimulatorThread()) {
		return;
	}

	ZoneScopedN("physics::RunRequests");
	all.running = true;
	while (true) {
		std::move_only_function<void()> work;
		{
			std::scoped_lock lock(all.mutex);
			if (all.queue.empty()) {
				break;
			}
			work = std::move(all.queue.front());
			all.queue.pop_front();
		}
		work();
		all.pending.fetch_sub(1, std::memory_order_release);
	}
	all.running = false;
}

void Simulator::requestSleep(BodyID id) {
	if (not onSimulatorThread()) {
		request([id] { sleepBody(id); });
		return;
	}
	runPendingRequests();
	sleepBody(id);
}

void Simulator::requestWake(BodyID id) {
	if (not onSimulatorThread()) {
		request([id] { wakeBody(id); });
		return;
	}
	runPendingRequests();
	wakeBody(id);
}

void Simulator::dropRigidbodyBinding(const toast::Box<Rigidbody>& node) {
	for (NodeBinding& binding : m_node_bindings) {
		if (binding.node != node) {
			continue;
		}
		for (ColliderBinding& collider : binding.colliders) {
			if (collider.node.exists()) {
				collider.node->assignShape({});
			}
		}
		destroyBody(binding.body);
	}
	std::erase_if(m_node_bindings, [&node](const NodeBinding& binding) { return binding.node == node; });
	invalidateBodyOwners();
}

void Simulator::dropVoxelBinding(const toast::Box<toast::VoxelNode>& node) {
	for (const VoxelNodeBinding& binding : m_voxel_bindings) {
		if (binding.node == node) {
			destroyFragmentsOf(binding.body);
			destroyBody(binding.body);
		}
	}
	std::erase_if(m_voxel_bindings, [&node](const VoxelNodeBinding& binding) { return binding.node == node; });
	invalidateBodyOwners();
}

auto Simulator::createBody(const BodyDescriptor& descriptor) -> BodyID {
	ZoneScopedN("physics::CreateBody");
	if (not mainThreadMutationAllowed()) {
		return {};
	}

	if (descriptor.type == BodyType::dynamic_body && (not std::isfinite(descriptor.mass) or descriptor.mass <= 0.0f)) {
		TOAST_WARN("Physics", "Rejected dynamic body with non-finite or non-positive mass");
		return {};
	}

	if (not std::isfinite(descriptor.gravity_scale)) {
		TOAST_WARN("Physics", "Rejected body with non-finite gravity scale");
		return {};
	}

	const float rotation_length_squared = glm::dot(descriptor.rotation, descriptor.rotation);
	if (not std::isfinite(rotation_length_squared) or rotation_length_squared <= 0.0f) {
		TOAST_WARN("Physics", "Rejected body with a non-finite or zero-length orientation");
		return {};
	}

	const glm::quat rotation = glm::normalize(descriptor.rotation);
	const float inverse_mass = descriptor.type == BodyType::dynamic_body ? 1.0f / descriptor.mass : 0.0f;

	// a negative damping would add energy every tick
	const auto clamped_damping = [](float damping) { return std::isfinite(damping) ? std::max(damping, 0.0f) : 0.0f; };

	Body body {
	  .type = descriptor.type,
	  .allow_sleep = descriptor.type == BodyType::dynamic_body && descriptor.allow_sleep,
	  .start_asleep = descriptor.type == BodyType::dynamic_body && descriptor.allow_sleep && descriptor.start_asleep &&
		                tunables().sleep_on_start,
	  .position = descriptor.position,
	  .rotation = rotation,
	  .previous_position = descriptor.position,
	  .previous_rotation = rotation,
	  .linear_velocity = descriptor.linear_velocity,
	  .angular_velocity = descriptor.angular_velocity,
	  .inverse_mass = inverse_mass,
	  .gravity_scale = descriptor.gravity_scale,
	  .lock_position = descriptor.lock_position,
	  .lock_rotation = descriptor.lock_rotation,
	  .linear_damping = clamped_damping(descriptor.linear_damping),
	  .angular_damping = clamped_damping(descriptor.angular_damping),
	  .drag_scale = descriptor.drag_scale,
	  .layers = descriptor.layers,
	};

	if (not m_free_body_slots.empty()) {
		// try reusing dead slots to avoid allocating
		const uint32_t index = m_free_body_slots.back();
		m_free_body_slots.pop_back();

		BodySlot& slot = m_bodies[index];
		slot.body = body;
		slot.occupied = true;
		return {.slot = index, .generation = slot.generation};
	}

	// best effort :(
	// just push back and regrow if needed
	const uint32_t index = static_cast<uint32_t>(m_bodies.size());
	m_bodies.emplace_back(BodySlot {.body = body, .generation = 1, .occupied = true});
	return {.slot = index, .generation = 1};
}

void Simulator::destroyBody(BodyID body) {
	ZoneScopedN("physics::DestroyBody");
	ZoneValue(static_cast<uint64_t>(body.slot));
	if (not mainThreadMutationAllowed()) {
		return;
	}

	if (not valid(body)) {
		return;
	}

	if (m_joint_count > 0) {
		for (uint32_t index = 0; index < m_joints.size(); ++index) {
			const JointSlot& joint_slot = m_joints[index];
			if (joint_slot.occupied && (joint_slot.joint.descriptor.body_a == body || joint_slot.joint.descriptor.body_b == body)) {
				destroyJoint({.slot = index, .generation = joint_slot.generation});
			}
		}
	}

	for (uint32_t index = 0; index < m_shapes.size(); ++index) {
		ShapeSlot& shape_slot = m_shapes[index];
		if (shape_slot.occupied && shape_slot.shape.owner == body) {
			destroyShape({.slot = index, .generation = shape_slot.generation});
		}
	}

	BodySlot& slot = m_bodies[body.slot];
	slot.occupied = false;
	// invalidate every stale handle
	++slot.generation;
	if (slot.generation == 0) {
		++slot.generation;
	}
	m_free_body_slots.emplace_back(body.slot);
}

auto Simulator::createJoint(const JointDescriptor& descriptor) -> JointID {
	ZoneScopedN("physics::CreateJoint");
	if (not mainThreadMutationAllowed()) {
		return {};
	}

	// An end without a body is the world
	JointDescriptor made = descriptor;
	const bool a_is_body = valid(made.body_a);
	const bool b_is_body = valid(made.body_b);
	if (not a_is_body && not b_is_body) {
		TOAST_WARN("Physics", "Rejected joint without a valid body");
		return {};
	}
	const bool holds_world = not(a_is_body && b_is_body);
	if (holds_world) {
		made.body_b = a_is_body ? made.body_a : made.body_b;
		made.body_a = {};
	} else if (made.body_a == made.body_b) {
		TOAST_WARN("Physics", "Rejected joint between a body and itself");
		return {};
	} else if (tryGetBody(made.body_a)->type == BodyType::dynamic_body && tryGetBody(made.body_b)->type != BodyType::dynamic_body) {
		std::swap(made.body_a, made.body_b);
	}

	const float frame_length_squared = glm::dot(made.frame, made.frame);
	if (not std::isfinite(frame_length_squared) || frame_length_squared <= 0.0f || not std::isfinite(made.anchor.x) ||
	    not std::isfinite(made.anchor.y) || not std::isfinite(made.anchor.z)) {
		TOAST_WARN("Physics", "Rejected joint with a non-finite anchor or a zero-length frame");
		return {};
	}
	made.frame = glm::normalize(made.frame);

	Body* body_a = holds_world ? &m_world_body : tryGetBody(made.body_a);
	Body* body_b = tryGetBody(made.body_b);

	Joint made_joint = _detail::makeJoint(made, *body_a, *body_b);
	if (not holds_world) {
		made_joint.voxel_end_a = voxelEndOf(made.body_a, made_joint.frame_a, made.voxel_anchor);
	}
	made_joint.voxel_end_b = voxelEndOf(made.body_b, made_joint.frame_b, made.voxel_anchor);
	made_joint.exclusion_active = made.exclude_collision && not holds_world && made_joint.levitating;
	JointSlot joint_slot {.joint = made_joint, .occupied = true};
	JointID id;
	if (not m_free_joint_slots.empty()) {
		id.slot = m_free_joint_slots.back();
		m_free_joint_slots.pop_back();
		joint_slot.generation = m_joints[id.slot].generation;
		m_joints[id.slot] = joint_slot;
	} else {
		id.slot = static_cast<uint32_t>(m_joints.size());
		m_joints.emplace_back(joint_slot);
	}
	id.generation = m_joints[id.slot].generation;
	++m_joint_count;

	if (made_joint.exclusion_active) {
		addExclusion(made.body_a, made.body_b);
	}
	wakeBody(made.body_a);
	wakeBody(made.body_b);
	return id;
}

void Simulator::destroyJoint(JointID joint) {
	ZoneScopedN("physics::DestroyJoint");
	if (not mainThreadMutationAllowed() || not valid(joint)) {
		return;
	}

	JointSlot& slot = m_joints[joint.slot];
	const JointDescriptor descriptor = slot.joint.descriptor;
	const bool held_exclusion = slot.joint.exclusion_active;
	slot.occupied = false;
	slot.joint = {};
	++slot.generation;
	if (slot.generation == 0) {
		++slot.generation;
	}
	m_free_joint_slots.emplace_back(joint.slot);
	--m_joint_count;

	if (held_exclusion && valid(descriptor.body_a) && valid(descriptor.body_b)) {
		removeExclusion(descriptor.body_a, descriptor.body_b);
	}
	// What hung from it falls
	wakeBody(descriptor.body_a);
	wakeBody(descriptor.body_b);
}

auto Simulator::valid(JointID joint) const -> bool {
	return joint.slot < m_joints.size() && m_joints[joint.slot].occupied && m_joints[joint.slot].generation == joint.generation;
}

auto Simulator::jointState(JointID joint) const -> std::optional<JointState> {
	if (not valid(joint)) {
		return std::nullopt;
	}
	const Joint& value = m_joints[joint.slot].joint;
	return JointState {.angle = value.hinge_angle, .position = value.slider_position};
}

auto Simulator::setJointParams(JointID joint, const JointParams& params) -> bool {
	if (not valid(joint)) {
		return false;
	}
	JointParams& current = m_joints[joint.slot].joint.descriptor.params;
	if (current.index() != params.index()) {
		return false;
	}
	current = params;
	wakeBody(m_joints[joint.slot].joint.descriptor.body_a);
	wakeBody(m_joints[joint.slot].joint.descriptor.body_b);
	return true;
}

void Simulator::addExclusion(BodyID a, BodyID b) {
	const uint64_t key = bodyPairKey(a, b);
	m_excluded_pairs.insert(std::upper_bound(m_excluded_pairs.begin(), m_excluded_pairs.end(), key), key);
}

void Simulator::removeExclusion(BodyID a, BodyID b) {
	const uint64_t key = bodyPairKey(a, b);
	const auto found = std::lower_bound(m_excluded_pairs.begin(), m_excluded_pairs.end(), key);
	if (found != m_excluded_pairs.end() && *found == key) {
		m_excluded_pairs.erase(found);
	}
}

// Contacts near a pin fight the joint and pump energy into the swing so they drop
void Simulator::adjustJointContacts(std::vector<Manifold>& manifolds) {
	if (m_joint_count == 0 || manifolds.empty()) {
		return;
	}

	for (const JointSlot& slot : m_joints) {
		const Joint& joint = slot.joint;
		if (not slot.occupied || joint.descriptor.exclude_collision || std::holds_alternative<FixedParams>(joint.descriptor.params)) {
			continue;
		}
		const bool hinge = std::holds_alternative<HingeParams>(joint.descriptor.params);
		const bool knuckle = hinge || std::holds_alternative<PinParams>(joint.descriptor.params);
		float restitution = 0.0f;
		if (const auto* hinge_params = std::get_if<HingeParams>(&joint.descriptor.params); hinge_params != nullptr) {
			restitution = hinge_params->limit_restitution;
		} else if (const auto* slider_params = std::get_if<SliderParams>(&joint.descriptor.params); slider_params != nullptr) {
			restitution = slider_params->limit_restitution;
		}
		const Body* body_a = tryGetBody(joint.descriptor.body_a);
		const Body* body_b = tryGetBody(joint.descriptor.body_b);
		if (body_a == nullptr || body_b == nullptr) {
			continue;
		}

		const glm::vec3 anchor = body_a->position + (body_a->rotation * joint.frame_a.position);
		const glm::vec3 axis = body_a->rotation * joint.frame_a.rotation * glm::vec3(0.0f, 0.0f, 1.0f);
		const auto in_knuckle = [&](const ContactPoint& contact) {
			const glm::vec3 offset = contact.position - anchor;
			const float distance = hinge ? glm::length(glm::cross(offset, axis)) : glm::length(offset);
			return knuckle && distance < k_joint_knuckle_radius;
		};

		for (Manifold& manifold : manifolds) {
			const bool between = (manifold.pair.a.body == joint.descriptor.body_a && manifold.pair.b.body == joint.descriptor.body_b) ||
			                     (manifold.pair.a.body == joint.descriptor.body_b && manifold.pair.b.body == joint.descriptor.body_a);
			if (not between) {
				continue;
			}
			uint8_t kept = 0;
			for (uint8_t index = 0; index < manifold.contact_count; ++index) {
				ContactPoint& contact = manifold.contacts[index];
				if (not in_knuckle(contact)) {
					contact.material.restitution = std::max(contact.material.restitution, restitution);
					manifold.contacts[kept++] = contact;
				}
			}
			manifold.contact_count = kept;
		}
	}
	std::erase_if(manifolds, [](const Manifold& manifold) { return manifold.contact_count == 0; });
}

void Simulator::jointBodies(const Joint& joint, Body*& body_a, Body*& body_b) {
	body_a = tryGetBody(joint.descriptor.body_a);
	body_b = tryGetBody(joint.descriptor.body_b);
	if (body_a == nullptr) {
		body_a = &m_world_body;
	}
	if (body_b == nullptr) {
		body_b = &m_world_body;
	}
}

void Simulator::prepareJoints(float dt) {
	m_joint_rows.resize(m_joints.size());
	m_joint_active.assign(m_joints.size(), 0);
	m_joint_hovering.assign(m_bodies.size(), 0);
	if (m_joint_count == 0) {
		return;
	}
	ZoneScopedN("physics::PrepareJoints");

	const auto awake_dynamic = [](const Body* body) {
		return body->type == BodyType::dynamic_body && body->enabled && body->awake;
	};
	for (size_t index = 0; index < m_joints.size(); ++index) {
		JointSlot& slot = m_joints[index];
		if (not slot.occupied) {
			continue;
		}
		if (slot.joint.levitating && std::holds_alternative<LevitationParams>(slot.joint.descriptor.params)) {
			for (const BodyID id : {slot.joint.descriptor.body_a, slot.joint.descriptor.body_b}) {
				if (valid(id)) {
					m_joint_hovering[id.slot] = 1;
				}
			}
		}

		Body* body_a = nullptr;
		Body* body_b = nullptr;
		jointBodies(slot.joint, body_a, body_b);
		if (body_a == nullptr || not body_a->enabled || not body_b->enabled || not(awake_dynamic(body_a) || awake_dynamic(body_b))) {
			continue;
		}

		m_joint_rows[index] = _detail::prepareJoint(slot.joint, *body_a, *body_b, dt);
		m_joint_active[index] = 1;
		++m_profile.joint_count;
	}
}

auto Simulator::createSphere(BodyID owner, const SphereShape& sphere, PhysicsMaterial material) -> ShapeID {
	ZoneScopedN("physics::CreateSphere");
	ZoneValue(static_cast<uint64_t>(owner.slot));
	if (not mainThreadMutationAllowed()) {
		return {};
	}

	if (not valid(owner)) {
		TOAST_WARN("Physics", "Rejected sphere registration for an invalid body");
		return {};
	}

	if (not std::isfinite(sphere.radius) or sphere.radius <= 0.0f || not std::isfinite(sphere.local_center.x) or
	    not std::isfinite(sphere.local_center.y) or not std::isfinite(sphere.local_center.z)) {
		TOAST_WARN("Physics", "Rejected sphere with invalid radius or local center");
		return {};
	}

	Shape shape {
	  .owner = owner,
	  .type = ShapeType::sphere,
	  .material = material,
	  .sphere = sphere,
	};

	if (not m_free_shape_slots.empty()) {
		const uint32_t index = m_free_shape_slots.back();
		m_free_shape_slots.pop_back();

		ShapeSlot& slot = m_shapes[index];
		slot.shape = shape;
		slot.occupied = true;
		return {.slot = index, .generation = slot.generation};
	}

	const uint32_t index = static_cast<uint32_t>(m_shapes.size());
	m_shapes.emplace_back(ShapeSlot {.shape = shape, .generation = 1, .occupied = true});
	return {.slot = index, .generation = 1};
}

auto Simulator::createBox(BodyID owner, const BoxShape& box, PhysicsMaterial material) -> ShapeID {
	ZoneScopedN("physics::CreateBox");
	ZoneValue(static_cast<uint64_t>(owner.slot));
	if (not mainThreadMutationAllowed()) {
		return {};
	}

	if (not valid(owner)) {
		TOAST_WARN("Physics", "Rejected box registration for an invalid body");
		return {};
	}

	const bool center_is_finite =
	    std::isfinite(box.local_center.x) && std::isfinite(box.local_center.y) && std::isfinite(box.local_center.z);
	const bool size_is_valid = std::isfinite(box.size.x) && box.size.x > 0.0f && std::isfinite(box.size.y) && box.size.y > 0.0f &&
	                           std::isfinite(box.size.z) && box.size.z > 0.0f;
	const float rotation_length_squared = glm::dot(box.local_rotation, box.local_rotation);
	if (not center_is_finite || not size_is_valid || not std::isfinite(rotation_length_squared) ||
	    rotation_length_squared <= 1.0e-10f) {
		TOAST_WARN("Physics", "Rejected box with invalid size, local center, or local rotation");
		return {};
	}

	BoxShape normalized_box = box;
	normalized_box.local_rotation = glm::normalize(box.local_rotation);

	Shape shape {
	  .owner = owner,
	  .type = ShapeType::box,
	  .material = material,
	  .box = normalized_box,
	};

	if (not m_free_shape_slots.empty()) {
		const uint32_t index = m_free_shape_slots.back();
		m_free_shape_slots.pop_back();

		ShapeSlot& slot = m_shapes[index];
		slot.shape = shape;
		slot.occupied = true;
		return {.slot = index, .generation = slot.generation};
	}

	const uint32_t index = static_cast<uint32_t>(m_shapes.size());
	m_shapes.emplace_back(ShapeSlot {.shape = shape, .generation = 1, .occupied = true});
	return {.slot = index, .generation = 1};
}

auto Simulator::createCapsule(BodyID owner, const CapsuleShape& capsule, PhysicsMaterial material) -> ShapeID {
	ZoneScopedN("physics::CreateCapsule");
	ZoneValue(static_cast<uint64_t>(owner.slot));
	if (not mainThreadMutationAllowed()) {
		return {};
	}

	if (not valid(owner)) {
		TOAST_WARN("Physics", "Rejected capsule registration for an invalid body");
		return {};
	}

	const bool center_is_finite =
	    std::isfinite(capsule.local_center.x) && std::isfinite(capsule.local_center.y) && std::isfinite(capsule.local_center.z);
	const bool dimensions_are_valid = std::isfinite(capsule.radius) && capsule.radius > 0.0f && std::isfinite(capsule.height) &&
	                                  capsule.height >= 2.0f * capsule.radius;
	const float rotation_length_squared = glm::dot(capsule.local_rotation, capsule.local_rotation);
	if (not center_is_finite || not dimensions_are_valid || not std::isfinite(rotation_length_squared) ||
	    rotation_length_squared <= 1.0e-10f) {
		TOAST_WARN("Physics", "Rejected capsule with invalid dimensions, local center, or local rotation");
		return {};
	}

	CapsuleShape normalized_capsule = capsule;
	normalized_capsule.local_rotation = glm::normalize(capsule.local_rotation);

	Shape shape {
	  .owner = owner,
	  .type = ShapeType::capsule,
	  .material = material,
	  .capsule = normalized_capsule,
	};

	if (not m_free_shape_slots.empty()) {
		const uint32_t index = m_free_shape_slots.back();
		m_free_shape_slots.pop_back();

		ShapeSlot& slot = m_shapes[index];
		slot.shape = shape;
		slot.occupied = true;
		return {.slot = index, .generation = slot.generation};
	}

	const uint32_t index = static_cast<uint32_t>(m_shapes.size());
	m_shapes.emplace_back(ShapeSlot {.shape = shape, .generation = 1, .occupied = true});
	return {.slot = index, .generation = 1};
}

auto Simulator::createVoxelShape(
    BodyID owner, const VoxelShape& shape, voxel::Volume& volume, const voxel::Palette& palette,
    const voxel::MaterialLibrary& materials
) -> ShapeID {
	std::unique_ptr<voxel::Volume> no_owned;
	return createVoxelShapeInternal(owner, shape, &volume, no_owned, palette, materials);
}

auto Simulator::createVoxelShape(
    BodyID owner, const VoxelShape& shape, voxel::Volume&& volume, const voxel::Palette& palette,
    const voxel::MaterialLibrary& materials
) -> ShapeID {
	auto owned = std::make_unique<voxel::Volume>(std::move(volume));
	return createVoxelShapeInternal(owner, shape, nullptr, owned, palette, materials);
}

auto Simulator::createVoxelShapeInternal(
    BodyID owner, const VoxelShape& shape, voxel::Volume* external, std::unique_ptr<voxel::Volume>& owned,
    const voxel::Palette& palette, const voxel::MaterialLibrary& materials, const voxel::MassMoments* known_moments
) -> ShapeID {
	ZoneScopedN("physics::CreateVoxelShape");
	ZoneValue(static_cast<uint64_t>(owner.slot));
	if (not mainThreadMutationAllowed()) {
		return {};
	}

	if ((owned != nullptr) == (external != nullptr)) {
		TOAST_WARN("Physics", "Rejected voxel shape that names neither exactly one owned nor one borrowed volume");
		return {};
	}
	voxel::Volume& volume = owned != nullptr ? *owned : *external;

	if (not valid(owner)) {
		TOAST_WARN("Physics", "Rejected voxel shape registration for an invalid body");
		return {};
	}

	const bool center_is_finite =
	    std::isfinite(shape.local_center.x) && std::isfinite(shape.local_center.y) && std::isfinite(shape.local_center.z);
	const float rotation_length_squared = glm::dot(shape.local_rotation, shape.local_rotation);
	const glm::uvec3 brick_dims = volume.brickDims();
	if (not center_is_finite || not std::isfinite(rotation_length_squared) || rotation_length_squared <= 1.0e-10f ||
	    brick_dims.x == 0 || brick_dims.y == 0 || brick_dims.z == 0) {
		TOAST_WARN("Physics", "Rejected voxel shape with invalid dimensions, local center, or local rotation");
		return {};
	}

	if (not voxel::validateLibrary(materials).empty() || not voxel::validatePalette(palette, materials).empty()) {
		TOAST_WARN("Physics", "Rejected voxel shape with an invalid palette or material library");
		return {};
	}

	const AnchorMask default_anchor_mask = tryGetBody(owner)->type != BodyType::dynamic_body ? k_anchor_bottom : k_anchor_null;

	voxel::VolumeSurface surface;
	voxel::MassMoments moments;
	AuthoredAnchors authored_anchors;
	{
		std::scoped_lock voxel_lock {voxelDataMutex()};
		surface.rebuild(volume);
		moments = known_moments != nullptr ? *known_moments : accumulateMassMoments(volume, palette, materials);
		if (hasAnchorFace(default_anchor_mask, AnchorFace::neg_z)) {
			authored_anchors = computeAuthoredAnchors(voxel::analyseConnectivity(volume), brick_dims);
		}
	}

	VoxelShapeData voxel_data {
	  .volume = &volume,
	  .surface = std::move(surface),
	  .moments = moments,
	  .palette = palette,
	  .materials = materials,
	  .solid_voxel_count = volume.solidVoxelCount(),
	  .anchor_mask = default_anchor_mask,
	  .authored_anchors = std::move(authored_anchors),
	  .owned_volume = std::move(owned),
	};

	VoxelDataID data_id;
	if (not m_free_voxel_shape_slots.empty()) {
		data_id.slot = m_free_voxel_shape_slots.back();
		m_free_voxel_shape_slots.pop_back();
		VoxelShapeSlot& slot = m_voxel_shapes[data_id.slot];
		slot.data.emplace(std::move(voxel_data));
		data_id.generation = slot.generation;
	} else {
		data_id.slot = static_cast<uint32_t>(m_voxel_shapes.size());
		m_voxel_shapes.emplace_back();
		VoxelShapeSlot& slot = m_voxel_shapes.back();
		slot.data.emplace(std::move(voxel_data));
		data_id.generation = slot.generation;
	}

	VoxelShape stored_shape = shape;
	stored_shape.data = data_id;
	stored_shape.local_rotation = glm::normalize(shape.local_rotation);
	stored_shape.local_bounds = computeOccupiedBounds(volume);

	Shape physics_shape {
	  .owner = owner,
	  .type = ShapeType::voxel,
	  .voxel = stored_shape,
	};

	if (not m_free_shape_slots.empty()) {
		const uint32_t index = m_free_shape_slots.back();
		m_free_shape_slots.pop_back();
		ShapeSlot& slot = m_shapes[index];
		slot.shape = physics_shape;
		slot.occupied = true;
		return {.slot = index, .generation = slot.generation};
	}

	const uint32_t index = static_cast<uint32_t>(m_shapes.size());
	m_shapes.emplace_back(ShapeSlot {.shape = physics_shape, .generation = 1, .occupied = true});
	return {.slot = index, .generation = 1};
}

namespace {

// overlap shape of a trigger
[[nodiscard]]
auto triggerProbe(const Trigger& trigger) -> std::optional<Shape> {
	for (const auto& child : trigger.children()) {
		if (const auto sphere = child.as<SphereCollider>(); sphere.exists() && sphere->enabled() && not sphere->disabled) {
			return Shape {
			  .type = ShapeType::sphere,
			  .sphere = {.local_center = sphere->position, .radius = sphere->radius},
			};
		}
		if (const auto box = child.as<BoxCollider>(); box.exists() && box->enabled() && not box->disabled) {
			return Shape {
			  .type = ShapeType::box,
			  .box = {.local_center = box->position, .local_rotation = box->rotation, .size = box->size},
			};
		}
		if (const auto capsule = child.as<CapsuleCollider>(); capsule.exists() && capsule->enabled() && not capsule->disabled) {
			return Shape {
			  .type = ShapeType::capsule,
			  .capsule = {
			              .local_center = capsule->position,
			              .local_rotation = capsule->rotation,
			              .radius = capsule->radius,
			              .height = capsule->height
			  },
			};
		}
	}
	return std::nullopt;
}

}

void Simulator::checkTriggers() {
	ZoneScoped;
	if (m_triggers.empty()) {
		return;
	}

	// handlers may create or destroy triggers while we fire their events
	std::vector<toast::Box<Trigger>> triggers = m_triggers;
	std::vector<BodyID> overlapping;
	for (auto& trigger : triggers) {
		if (not trigger.exists()) {
			continue;
		}
		// Trigger::onDisable already sent the exits
		if (not trigger->enabled()) {
			continue;
		}

		overlapping.clear();
		trigger->syncTransform();
		if (const auto probe = triggerProbe(*trigger); probe.has_value()) {
			BodyID ignored;
			if (const auto body = trigger->parent().as<Rigidbody>(); body.exists()) {
				ignored = body->bodyID();
			}
			const LayerFilter layers {.included = trigger->included, .excluded = trigger->excluded};
			overlapShape(ignored, layers, *probe, trigger->world_position, trigger->world_rotation, overlapping);
		}
		trigger->updateOverlaps(overlapping);
	}
}

auto Simulator::createVoxelShape(BodyID owner, toast::VoxelNode& node, toast::VoxelPart* part) -> ShapeID {
	const voxel::Palette* palette = node.resolvedPalette();
	if (palette == nullptr) {
		palette = &voxel::defaultPalette();
	}

	// TODO:
	const voxel::MaterialLibrary* materials = node.resolvedMaterialLibrary();
	if (materials == nullptr) {
		materials = &placeholderMaterialLibrary();
	}

	node.syncTransform();
	const bool has_unit_scale =
	    glm::all(glm::lessThanEqual(glm::abs(node.world_scale - glm::vec3(1.0f)), glm::vec3(unit_scale_tolerance)));
	if (not has_unit_scale) {
		TOAST_WARN("Physics", "Voxel node '{}' cannot register with non-unit world scale", node.name());
		return {};
	}

	voxel::Volume* volume = nullptr;
	{
		std::scoped_lock voxel_lock {voxelDataMutex()};
		volume = part != nullptr ? part->volume.get() : node.volume();
	}
	if (volume == nullptr) {
		TOAST_WARN("Physics", "Voxel node '{}' has no instantiated volume to collide against", node.name());
		return {};
	}

	const glm::ivec3 origin = part != nullptr ? part->origin : node.voxelOrigin();
	const VoxelShape voxel_shape {.local_center = glm::vec3(origin) * voxel::k_voxel_size};

	const ShapeID shape = createVoxelShape(owner, voxel_shape, *volume, *palette, *materials);
	const Shape* stored_shape = tryGetShape(shape);
	if (stored_shape != nullptr) {
		if (VoxelShapeData* data = tryGetVoxelData(stored_shape->voxel.data)) {
			if (node.break_anchor == toast::BreakAnchor::largest_piece) {
				data->anchor_mask = k_anchor_null;
			}
			data->source_revision = part != nullptr ? part->revision : node.revision();
			data->palette_uid = node.paletteUid();
			bool& split_pending = part != nullptr ? part->split_pending : node.m_split_pending;
			if (split_pending) {
				data->connectivity_dirty = true;
				m_connectivity_scan_needed = true;
				split_pending = false;
			}
		}
	}
	return shape;
}

void Simulator::destroyShape(ShapeID shape) {
	ZoneScopedN("physics::DestroyShape");
	ZoneValue(static_cast<uint64_t>(shape.slot));
	if (not mainThreadMutationAllowed()) {
		return;
	}

	if (not valid(shape)) {
		return;
	}

	ShapeSlot& slot = m_shapes[shape.slot];
	if (slot.shape.type == ShapeType::voxel) {
		{
			std::scoped_lock voxel_lock {voxelDataMutex()};
			std::erase_if(m_voxel_render_records, [shape](const VoxelRenderRecord& record) { return record.shape == shape; });
		}
		destroyVoxelData(slot.shape.voxel.data);
	}
	slot.occupied = false;
	++slot.revision;
	if (slot.revision == 0) {
		++slot.revision;
	}
	++slot.generation;
	if (slot.generation == 0) {
		++slot.generation;
	}
	m_free_shape_slots.emplace_back(shape.slot);
}

auto Simulator::valid(ShapeID shape) const -> bool {
	return shape.slot < m_shapes.size() && m_shapes[shape.slot].occupied && m_shapes[shape.slot].generation == shape.generation;
}

auto Simulator::shapeRevision(ShapeID shape) const -> uint32_t {
	return valid(shape) ? m_shapes[shape.slot].revision : 0;
}

void Simulator::incrementShapeRevision(ShapeID shape) {
	if (not valid(shape)) {
		return;
	}

	ShapeSlot& slot = m_shapes[shape.slot];
	++slot.revision;
	if (slot.revision == 0) {
		++slot.revision;
	}
}

auto Simulator::tryGetShape(ShapeID shape) -> Shape* {
	return valid(shape) ? &m_shapes[shape.slot].shape : nullptr;
}

auto Simulator::tryGetShape(ShapeID shape) const -> const Shape* {
	return valid(shape) ? &m_shapes[shape.slot].shape : nullptr;
}

auto Simulator::valid(VoxelDataID data) const -> bool {
	return data.slot < m_voxel_shapes.size() && m_voxel_shapes[data.slot].data.has_value() &&
	       m_voxel_shapes[data.slot].generation == data.generation;
}

auto Simulator::tryGetVoxelData(VoxelDataID data) -> VoxelShapeData* {
	if (not instance->mainThreadMutationAllowed()) {
		return nullptr;
	}
	return instance->valid(data) ? &*(instance->m_voxel_shapes)[data.slot].data : nullptr;
}

auto Simulator::tryGetVoxelDataConst(VoxelDataID data) -> const VoxelShapeData* {
	return instance->valid(data) ? &*(instance->m_voxel_shapes)[data.slot].data : nullptr;
}

void Simulator::destroyVoxelData(VoxelDataID data) {
	if (not mainThreadMutationAllowed()) {
		return;
	}
	if (not valid(data)) {
		return;
	}

	std::scoped_lock voxel_lock {voxelDataMutex()};
	VoxelShapeSlot& slot = m_voxel_shapes[data.slot];
	slot.data.reset();
	++slot.generation;
	if (slot.generation == 0) {
		++slot.generation;
	}
	m_free_voxel_shape_slots.emplace_back(data.slot);
}

namespace {

auto dragBoxAreaAxis(const glm::vec3& h) -> glm::vec3 {
	return 4.0f * glm::vec3 {h.y * h.z, h.x * h.z, h.x * h.y};
}

struct PrimitiveMass {
	float volume = 0.0f;
	glm::vec3 center = {};
	glm::mat3 unit_inertia = {0.0f};
	glm::vec3 half_extents = {};
	float radius = 0.0f;
};

[[nodiscard]]
auto primitiveMass(const Shape& shape) -> std::optional<PrimitiveMass> {
	PrimitiveMass part;
	part.center = shape.getLocalCenter();

	glm::vec3 unit_diagonal = {};
	glm::vec3 local_half = {};
	switch (shape.type) {
		case ShapeType::sphere: {
			const float radius = shape.sphere.radius;
			part.volume = (4.0f / 3.0f) * glm::pi<float>() * radius * radius * radius;
			// I = 2/5 m r2
			unit_diagonal = glm::vec3 {0.4f * radius * radius};
			local_half = glm::vec3 {radius};
			part.radius = radius;
			break;
		}
		case ShapeType::box: {
			const glm::vec3 size = shape.box.size;
			part.volume = size.x * size.y * size.z;
			// Ix = 1/12 m (h2 + d2)
			unit_diagonal =
			    glm::vec3 {
			      (size.y * size.y) + (size.z * size.z),
			      (size.x * size.x) + (size.z * size.z),
			      (size.x * size.x) + (size.y * size.y),
			    } /
			    12.0f;
			local_half = size * 0.5f;
			part.radius = 0.5f * glm::length(size);
			break;
		}
		case ShapeType::capsule: {
			const float radius = shape.capsule.radius;
			const float height = shape.capsule.height;
			part.volume = (glm::pi<float>() * radius * radius * height) + ((4.0f / 3.0f) * glm::pi<float>() * radius * radius * radius);
			const float diameter_sq = 4.0f * radius * radius;
			const float side = (diameter_sq + (height * height)) / 12.0f;
			unit_diagonal = glm::vec3 {side, side, (diameter_sq + diameter_sq) / 12.0f};
			local_half = glm::vec3 {radius, radius, (0.5f * height) + radius};
			part.radius = (0.5f * height) + radius;
			break;
		}
		default: return std::nullopt;
	}

	const auto usable = [](float value) { return std::isfinite(value) && value > 0.0f; };
	if (not usable(part.volume) || not usable(unit_diagonal.x) || not usable(unit_diagonal.y) || not usable(unit_diagonal.z)) {
		return std::nullopt;
	}

	glm::mat3 diagonal = {0.0f};
	diagonal[0][0] = unit_diagonal.x;
	diagonal[1][1] = unit_diagonal.y;
	diagonal[2][2] = unit_diagonal.z;
	const glm::mat3 rotation = glm::mat3_cast(shape.getLocalRotation());
	part.unit_inertia = rotation * diagonal * glm::transpose(rotation);

	const glm::mat3 absolute_rotation {glm::abs(rotation[0]), glm::abs(rotation[1]), glm::abs(rotation[2])};
	part.half_extents = absolute_rotation * local_half;
	return part;
}

[[nodiscard]]
auto combinePrimitiveMass(Body& body, std::span<const Shape* const> shapes) -> bool {
	std::vector<PrimitiveMass> parts;
	parts.reserve(shapes.size());
	float total_volume = 0.0f;
	for (const Shape* shape : shapes) {
		std::optional<PrimitiveMass> part = primitiveMass(*shape);
		if (not part) {
			TOAST_WARN("Physics", "rebuildMassProperties() was aborted: invalid or unknown shape");
			return false;
		}
		total_volume += part->volume;
		parts.push_back(*part);
	}

	const float mass = 1.0f / body.inverse_mass;
	glm::vec3 center = {};
	for (const PrimitiveMass& part : parts) {
		center += part.center * (part.volume / total_volume);
	}

	// its own inertia plus steiner
	glm::mat3 inertia = {0.0f};
	for (const PrimitiveMass& part : parts) {
		const glm::vec3 offset = part.center - center;
		const float part_mass = mass * part.volume / total_volume;
		inertia +=
		    part_mass * (part.unit_inertia + (glm::dot(offset, offset) * glm::mat3 {1.0f}) - glm::outerProduct(offset, offset));
	}

	const glm::mat3 inverse_inertia = glm::inverse(inertia);
	if (not std::isfinite(inverse_inertia[0][0]) || not std::isfinite(inverse_inertia[1][1]) ||
	    not std::isfinite(inverse_inertia[2][2])) {
		TOAST_WARN("Physics", "rebuildMassProperties() was aborted: singular inertia");
		return false;
	}

	body.local_center_of_mass = center;
	body.inverse_inertia_local = inverse_inertia;
	const glm::mat3 rotation = glm::mat3_cast(body.rotation);
	body.inverse_inertia_world = rotation * body.inverse_inertia_local * glm::transpose(rotation);

	body.extent_radius = 0.0f;
	glm::vec3 box_min = glm::vec3 {std::numeric_limits<float>::max()};
	glm::vec3 box_max = glm::vec3 {std::numeric_limits<float>::lowest()};
	for (const PrimitiveMass& part : parts) {
		body.extent_radius = std::max(body.extent_radius, glm::length(part.center - center) + part.radius);
		box_min = glm::min(box_min, part.center - part.half_extents);
		box_max = glm::max(box_max, part.center + part.half_extents);
	}

	// Drag
	if (shapes.size() == 1) {
		const Shape& shape = *shapes[0];
		switch (shape.type) {
			case ShapeType::sphere:
				body.drag_area_base = glm::pi<float>() * shape.sphere.radius * shape.sphere.radius;
				body.drag_coefficient = 0.47f;
				break;
			case ShapeType::box:
				body.drag_area_axis = dragBoxAreaAxis(shape.box.size * 0.5f);
				body.drag_coefficient = 1.05f;
				break;
			case ShapeType::capsule:
				// just treat like a box ngl
				body.drag_area_axis = dragBoxAreaAxis({shape.capsule.radius, shape.capsule.radius, 0.5f * shape.capsule.height});
				body.drag_coefficient = 0.82f;
				break;
			default: break;
		}
	} else {
		body.drag_area_axis = dragBoxAreaAxis((box_max - box_min) * 0.5f);
		body.drag_coefficient = 1.05f;
	}
	return true;
}

}

void Simulator::rebuildMassProperties(BodyID id) {
	ZoneScopedN("physics::RebuildMassProperties");
	ZoneValue(static_cast<uint64_t>(id.slot));

	auto* body = tryGetBody(id);
	if (not body) {
		TOAST_WARN("Physics", "rebuildMassProperties() was aborted: invalid body");
		return;
	}

	const glm::vec3 previous_center_of_mass = body->local_center_of_mass;
	body->inverse_inertia_local = {0.0f};
	body->inverse_inertia_world = {0.0f};
	body->drag_area_base = 0;
	body->drag_area_axis = {};
	body->drag_coefficient = 0.0f;
	body->local_center_of_mass = {};
	if (body->inverse_mass == 0.0f) {
		// static and kinematic bodies we just set inertia to 0
		// this is not a sanity check
		return;
	}

	std::vector<ShapeID> shapes;
	for (const auto& [index, slot] : m_shapes | std::views::enumerate) {
		if (not slot.occupied) {
			continue;
		}
		if (slot.shape.owner != id) {
			continue;
		}
		shapes.emplace_back(
		    ShapeID {
		      .slot = static_cast<uint32_t>(index),
		      .generation = slot.generation,
		    }
		);
	}

	if (shapes.empty()) {
		TOAST_WARN("Physics", "rebuildMassProperties() was aborted: no colliders");
		return;
	}

	auto* shape = tryGetShape(shapes[0]);
	if (not shape) {
		TOAST_WARN("Physics", "rebuildMassProperties() was aborted: invalid shape");
		return;
	}

	switch (shape->type) {
		case ShapeType::voxel: {
			const VoxelShapeData* voxel_data = tryGetVoxelData(shape->voxel.data);
			if (voxel_data == nullptr || voxel_data->volume == nullptr) {
				TOAST_WARN("Physics", "rebuildMassProperties() was aborted: invalid voxel data");
				return;
			}

			if (voxel_data->moments.isEmpty()) {
				TOAST_WARN("Physics", "rebuildMassProperties() was aborted: voxel shape has no solid voxels");
				return;
			}

			const voxel::MassProperties properties = voxel::resolve(voxel_data->moments);
			if (not std::isfinite(properties.mass) || properties.mass <= 0.0f || not std::isfinite(properties.inertia[0][0]) ||
			    not std::isfinite(properties.inertia[1][1]) || not std::isfinite(properties.inertia[2][2])) {
				TOAST_WARN("Physics", "rebuildMassProperties() was aborted: invalid voxel mass properties");
				return;
			}

			const glm::mat3 local_rotation = glm::mat3_cast(shape->voxel.local_rotation);
			const glm::mat3 inertia = local_rotation * properties.inertia * glm::transpose(local_rotation);
			const glm::mat3 inverse_inertia = glm::inverse(inertia);
			if (not std::isfinite(inverse_inertia[0][0]) || not std::isfinite(inverse_inertia[1][1]) ||
			    not std::isfinite(inverse_inertia[2][2])) {
				TOAST_WARN("Physics", "rebuildMassProperties() was aborted: singular voxel inertia");
				return;
			}

			body->inverse_mass = 1.0f / properties.mass;
			body->local_center_of_mass = shape->voxel.local_center + shape->voxel.local_rotation * properties.center_of_mass;
			body->inverse_inertia_local = inverse_inertia;
			const glm::mat3 rotation = glm::mat3_cast(body->rotation);
			body->inverse_inertia_world = rotation * body->inverse_inertia_local * glm::transpose(rotation);

			using namespace glm;
			const vec3 center = inverse(shape->voxel.local_rotation) * (body->local_center_of_mass - shape->voxel.local_center);
			const AABB& bounds = shape->voxel.local_bounds;
			float farthest_squared = 0.0f;
			for (int corner = 0; corner < 8; ++corner) {
				const glm::vec3 point {
				  (corner & 1) != 0 ? bounds.max.x : bounds.min.x,
				  (corner & 2) != 0 ? bounds.max.y : bounds.min.y,
				  (corner & 4) != 0 ? bounds.max.z : bounds.min.z,
				};
				const vec3 offset = point - center;
				farthest_squared = std::max(farthest_squared, glm::dot(offset, offset));
			}
			body->extent_radius = std::sqrt(farthest_squared);

			// Drag
			// the value from the AABB is good enough
			body->drag_area_axis = dragBoxAreaAxis((bounds.max - bounds.min) * 0.5f);
			body->drag_coefficient = 1.05f;

			break;
		}
		default: {
			std::vector<const Shape*> primitives;
			primitives.reserve(shapes.size());
			for (const ShapeID shape_id : shapes) {
				const Shape* primitive = tryGetShape(shape_id);
				if (not primitive) {
					TOAST_WARN("Physics", "rebuildMassProperties() was aborted: invalid shape");
					return;
				}
				primitives.push_back(primitive);
			}
			if (not combinePrimitiveMass(*body, primitives)) {
				return;
			}
			break;
		}
	}

	const glm::vec3 center_shift = body->rotation * (body->local_center_of_mass - previous_center_of_mass);
	body->linear_velocity += glm::cross(body->angular_velocity, center_shift);
	body->drag_coefficient *= body->drag_scale;
}

auto Simulator::valid(BodyID body) const -> bool {
	return body.slot < m_bodies.size() && m_bodies[body.slot].occupied && m_bodies[body.slot].generation == body.generation;
}

auto Simulator::state(BodyID body) const -> std::optional<BodyState> {
	const Body* value = tryGetBody(body);
	if (not value) {
		return std::nullopt;
	}

	return BodyState {
	  .type = value->type,
	  .awake = value->awake,
	  .position = value->position,
	  .rotation = value->rotation,
	  .previous_position = value->previous_position,
	  .previous_rotation = value->previous_rotation,
	  .linear_velocity = value->linear_velocity,
	  .angular_velocity = value->angular_velocity,
	  .inverse_mass = value->inverse_mass,
	  .local_center_of_mass = value->local_center_of_mass
	};
}

auto Simulator::massProperties(BodyID body) const -> std::optional<BodyMassProperties> {
	const Body* value = tryGetBody(body);
	if (not value) {
		return std::nullopt;
	}

	return BodyMassProperties {
	  .mass = value->inverse_mass > 0.0f ? 1.0f / value->inverse_mass : 0.0f,
	  .local_center_of_mass = value->local_center_of_mass,
	  .inverse_inertia_local = value->inverse_inertia_local,
	};
}

auto Simulator::shapeWorldBounds(ShapeID shape) -> std::optional<AABB> {
	if (not instance) {
		return std::nullopt;
	}

	const Shape* value = instance->tryGetShape(shape);
	if (not value) {
		return std::nullopt;
	}

	const Body* body = instance->tryGetBody(value->owner);
	if (not body) {
		return std::nullopt;
	}

	return worldShapeBounds(*body, *value);
}

auto Simulator::setTransform(BodyID body, const glm::vec3& position, const glm::quat& rotation) -> bool {
	ZoneScopedN("physics::SetTransform");
	ZoneValue(static_cast<uint64_t>(body.slot));
	if (not mainThreadMutationAllowed()) {
		return false;
	}

	Body* value = tryGetBody(body);
	const float rotation_length_squared = glm::dot(rotation, rotation);
	if (not value or not std::isfinite(rotation_length_squared) or rotation_length_squared <= 0.0f) {
		return false;
	}

	const glm::quat normalized_rotation = glm::normalize(rotation);
	value->position = position;
	value->rotation = normalized_rotation;
	value->previous_position = position;
	value->previous_rotation = normalized_rotation;
	wakeBody(body);
	wakeBodiesTouching(body);
	return true;
}

void Simulator::followNodeTransform(BodyID id, const glm::vec3& position, const glm::quat& rotation) {
	Body* body = tryGetBody(id);
	if (body == nullptr || body->type != BodyType::kinematic_body) {
		setTransform(id, position, rotation);
		return;
	}

	// Kinematic bodies never integrate so the velocity only feeds contacts, letting an animated body push
	const float dt = static_cast<float>(Accumulator::fixedDelta());
	const glm::vec3 previous_center = body->worldCenterOfMass();
	glm::quat delta = glm::normalize(rotation) * glm::conjugate(body->rotation);
	if (delta.w < 0.0f) {
		delta = -delta;
	}
	if (not setTransform(id, position, rotation)) {
		return;
	}
	body = tryGetBody(id);
	if (body == nullptr || not std::isfinite(dt) || dt <= 0.0f) {
		return;
	}
	body->linear_velocity = (body->worldCenterOfMass() - previous_center) / dt;
	const float angle = 2.0f * std::acos(std::clamp(delta.w, -1.0f, 1.0f));
	const float sin_half = std::sqrt(std::max(1.0f - (delta.w * delta.w), 0.0f));
	body->angular_velocity = sin_half > 1.0e-6f ? glm::vec3(delta.x, delta.y, delta.z) / sin_half * (angle / dt) : glm::vec3 {0.0f};
}

auto Simulator::setLinearVelocity(BodyID body, const glm::vec3& velocity) -> bool {
	ZoneScopedN("physics::SetLinearVelocity");
	ZoneValue(static_cast<uint64_t>(body.slot));
	if (not mainThreadMutationAllowed()) {
		return false;
	}

	Body* value = tryGetBody(body);
	if (not value) {
		return false;
	}

	value->linear_velocity = velocity;
	wakeBody(body);
	wakeBodiesTouching(body);
	return true;
}

void Simulator::recordDamage(DamageCommand&& command) {
	std::scoped_lock lock {m_damage_mutex};
	m_damage_commands.emplace_back(command);
}

void Simulator::applyDamageCommands() {
	ZoneScopedN("physics::ApplyDamageCommands");
	m_debug_dirty_bricks.clear();

	std::vector<DamageCommand> c;
	{
		std::scoped_lock lock {m_damage_mutex};
		c = std::move(m_damage_commands);
		m_damage_commands.clear();
	}

	ZoneValue(static_cast<uint64_t>(c.size()));
	m_profile.damage_commands = c.size();

	for (const auto& command : c) {
		applyDamageCommand(command);
	}
}

void Simulator::applyDamageCommand(const DamageCommand& c) {
	ZoneScopedN("physics::ApplyDamage");

	if (not mainThreadMutationAllowed()) {
		return;
	}
	if (not std::isfinite(c.fracture_radius) || c.fracture_radius <= 0.0f || not std::isfinite(c.energy_density)) {
		return;
	}

	Shape* shape = tryGetShape(c.shape);
	if (shape == nullptr || shape->type != ShapeType::voxel) {
		return;
	}
	VoxelShapeData* data = tryGetVoxelData(shape->voxel.data);
	if (data == nullptr || data->volume == nullptr) {
		return;
	}
	Body* body = tryGetBody(shape->owner);
	if (body == nullptr) {
		return;
	}

	// we get the position in volume space
	glm::vec3 in_body_frame = glm::inverse(body->rotation) * (c.world_center - body->position);
	const glm::quat inverse_local = glm::inverse(shape->voxel.local_rotation);
	glm::vec3 local_center = inverse_local * (in_body_frame - shape->voxel.local_center);
	const float direction_length = glm::length(c.direction);
	const glm::vec3 local_direction = std::isfinite(direction_length) && direction_length > 1.0e-6f
	                                      ? inverse_local * (glm::inverse(body->rotation) * (c.direction / direction_length))
	                                      : glm::vec3 {0.0f};

	voxel::Volume& volume = *data->volume;

	std::vector<glm::ivec3> dirty_bricks;
	uint32_t removed = 0;
	glm::vec3 removed_sum {0.0f};
	Crater crater;
	SmashPieces unglued;
	std::vector<DebrisVoxel> debris_voxels;

	{
		std::scoped_lock voxel_lock {voxelDataMutex()};

		const uint64_t seed = c.seed != 0 ? c.seed : fractureSeed(c.source, c.shape, local_center, m_tick_index);

		crater = planCrater(
		    volume,
		    data->palette,
		    data->materials,
		    FractureRequest {
		      .point = local_center,
		      .direction = local_direction,
		      .radius = c.fracture_radius,
		      .energy_density = c.energy_density,
		      .max_hardness = c.max_hardness,
		      .seed = seed,
		    }
		);
		if (not crater.breaks) {
			return;
		}

		const float shell = glm::max(c.shell_voxels, 0.0f) * voxel::k_voxel_size;
		const float reach = craterMaxRadius(crater);
		const float reach_squared = reach * reach;

		const glm::ivec3 voxel_dims = glm::ivec3(volume.voxelDims());
		glm::ivec3 first = glm::ivec3(glm::floor((glm::min(crater.start, crater.end) - glm::vec3(reach)) / voxel::k_voxel_size));
		glm::ivec3 last = glm::ivec3(glm::ceil((glm::max(crater.start, crater.end) + glm::vec3(reach)) / voxel::k_voxel_size)) - 1;
		first = glm::clamp(first, glm::ivec3(0), voxel_dims - 1);
		last = glm::clamp(last, glm::ivec3(0), voxel_dims - 1);
		if (first.x > last.x || first.y > last.y || first.z > last.z) {
			return;
		}

		const auto brick_dim = static_cast<int32_t>(voxel::k_brick_dim);
		const glm::ivec3 first_brick = voxel::brickOf(first);
		const glm::ivec3 last_brick = voxel::brickOf(last);

		struct Doomed {
			// we 100% need to remove this voxels
			glm::ivec3 voxel;
			glm::ivec3 brick;
			uint16_t density;
			uint8_t material;
		};

		std::vector<Doomed> doomed;
		std::vector<CoreVoxel> core;

		// cracks in the band around the crater
		const ShatterPlan shatter = planShatter(volume, data->palette, data->materials, crater, c.max_hardness);

		const float seal_floor = glm::max(craterMinRadius(crater) - voxel::k_voxel_size, 0.0f);
		const float seal_floor_squared = seal_floor * seal_floor;
		const std::array<glm::ivec3, 6> k_face_offsets {
		  glm::ivec3 { 1,  0,  0},
		  glm::ivec3 {-1,  0,  0},
		  glm::ivec3 { 0,  1,  0},
		  glm::ivec3 { 0, -1,  0},
		  glm::ivec3 { 0,  0,  1},
		  glm::ivec3 { 0,  0, -1},
		};
		const auto touches_outside = [&](const glm::ivec3& v) {
			for (const glm::ivec3& offset : k_face_offsets) {
				const glm::vec3 center = (glm::vec3 {v + offset} + 0.5f) * voxel::k_voxel_size;
				const float radius = craterRadiusAt(crater, center);
				if (pointSegmentDistanceSquared(center, crater.start, crater.end) > radius * radius) {
					return true;
				}
			}
			return false;
		};

		{
			ZoneNamedN(scan_zone, "physics::ApplyDamage::Scan", true);    // NOLINT
			for (int32_t bz = first_brick.z; bz <= last_brick.z; ++bz) {
				for (int32_t by = first_brick.y; by <= last_brick.y; ++by) {
					for (int32_t bx = first_brick.x; bx <= last_brick.x; ++bx) {
						const glm::ivec3 brick {bx, by, bz};
						if (volume.entryAt(brick).tag() == voxel::BrickTag::empty) {
							continue;
						}

						const glm::ivec3 brick_first = glm::max(first, brick * brick_dim);
						const glm::ivec3 brick_last = glm::min(last, brick * brick_dim + (brick_dim - 1));
						for (int32_t z = brick_first.z; z <= brick_last.z; ++z) {
							for (int32_t y = brick_first.y; y <= brick_last.y; ++y) {
								for (int32_t x = brick_first.x; x <= brick_last.x; ++x) {
									const glm::ivec3 v {x, y, z};

									const uint8_t palette_index = volume.materialAt(v);
									if (palette_index == voxel::k_empty_palette_index) {
										continue;
									}

									const glm::vec3 voxel_center = (glm::vec3 {v} + 0.5f) * voxel::k_voxel_size;
									const float distance_squared = pointSegmentDistanceSquared(voxel_center, crater.start, crater.end);
									// cheap reject before paying for 8 noise taps
									if (distance_squared > reach_squared) {
										continue;
									}
									const float outer = craterRadiusAt(crater, voxel_center);
									const float inner = shell > 0.0f ? glm::max(outer - shell, 0.0f) : 0.0f;
									if (distance_squared > outer * outer) {
										continue;
									}
									const bool in_core =
									    distance_squared < inner * inner && not(distance_squared >= seal_floor_squared && touches_outside(v));
									if (not damageReaches(
									        crater.reachable, volume, v, closestPointOnSegment(voxel_center, crater.start, crater.end), voxel_center
									    )) {
										continue;
									}

									const uint32_t material_index = voxel::resolveMaterialIndex(data->palette, data->materials, palette_index);
									const voxel::PhysicalMaterial& material = data->materials.materials[material_index];
									if (not hitBreaks(material, c.energy_density, c.max_hardness)) {
										continue;
									}

									if (in_core) {
										// stays in the wall for now
										core.push_back({.voxel = v, .center = voxel_center});
										continue;
									}
									doomed.push_back({.voxel = v, .brick = brick, .density = material.density, .material = palette_index});
								}
							}
						}
					}
				}
			}
		}

		// crater voxels and crack voxels go through the same write path
		std::unordered_set<uint64_t> dirty_seen;
		const auto carve = [&](const glm::ivec3& v, uint8_t palette_index, uint16_t density) {
			const voxel::Volume::VoxelWrite write = volume.setVoxel(v, voxel::k_empty_palette_index);
			if (not write.changed) {
				return;
			}
			data->moments.remove(v.x, v.y, v.z, density);
			data->solid_voxel_count -= data->solid_voxel_count > 0 ? 1u : 0u;
			data->connectivity_dirty = true;
			m_connectivity_scan_needed = true;
			++removed;
			removed_sum += glm::vec3(v);
			const glm::ivec3 brick = voxel::brickOf(v);
			if (dirty_seen.insert(voxelKey(brick)).second) {
				dirty_bricks.push_back(brick);
			}
			debris_voxels.push_back({.voxel = v, .material = palette_index});
		};
		{
			ZoneNamedN(carve_zone, "physics::ApplyDamage::Carve", true);    // NOLINT
			for (const Doomed& d : doomed) {
				carve(d.voxel, d.material, d.density);
			}

			// fragmenting
			const CoreSplit core_split = planCoreSplit(core, crater);
			for (const glm::ivec3& v : core_split.crack) {
				const uint8_t palette_index = volume.materialAt(v);
				if (palette_index == voxel::k_empty_palette_index) {
					continue;
				}
				const uint32_t material_index = voxel::resolveMaterialIndex(data->palette, data->materials, palette_index);
				carve(v, palette_index, data->materials.materials[material_index].density);
			}

			for (const glm::ivec3& v : shatter.crack) {
				const uint8_t palette_index = volume.materialAt(v);
				if (palette_index == voxel::k_empty_palette_index) {
					continue;
				}
				const uint32_t material_index = voxel::resolveMaterialIndex(data->palette, data->materials, palette_index);
				carve(v, palette_index, data->materials.materials[material_index].density);
			}
		}

		if (dirty_bricks.empty()) {
			return;
		}

		data->surface.repairBricks(volume, dirty_bricks);
		for (const glm::ivec3& brick : dirty_bricks) {
			m_debug_dirty_bricks.push_back({.shape = c.shape, .brick = brick});
		}

		// whatever the hit can break that was stuck to what it cannot comes off whole
		const UnglueRegion& region = crater.unglue;
		if (not region.empty()) {
			// shards for a material that shatters
			const std::vector<glm::vec3> seeds = shardSeeds(region, crater);
			unglued = collectCellPieces(
			    volume,
			    data->palette,
			    data->materials,
			    region.low,
			    region.high,
			    [&](const glm::vec3& center, const voxel::PhysicalMaterial&) {
				    return region.keys.contains(voxelKey(glm::ivec3(glm::floor(center / voxel::k_voxel_size))));
			    },
			    [&](const glm::ivec3& v) {
				    return seeds.empty() ? 0u : nearestSeed(seeds, (glm::vec3 {v} + 0.5f) * voxel::k_voxel_size);
			    }
			);
		}
	}

	if (not debris_voxels.empty()) {
		const DebrisBlast blast {.start = crater.start, .end = crater.end, .energy = crater.debris_energy};
		emitDebris(c.shape, debris_voxels, &blast, c.push.has_value() ? &*c.push : nullptr, crater.seed);
	}

	ZoneValue(static_cast<uint64_t>(dirty_bricks.size()));
	m_profile.dirty_bricks += dirty_bricks.size();
	m_profile.surface_bricks_repaired += dirty_bricks.size();

	// Carving does not bump the shape revision so its contacts stay warm
	++data->surface_revision;
	shape->voxel.local_bounds = computeOccupiedBounds(volume);

	// A damage without a push leaves the one of an earlier damage waiting since both end up in the same result
	if (c.push.has_value()) {
		data->pending_push = c.push;
	}

	for (VoxelNodeBinding& binding : m_voxel_bindings) {
		if (binding.shape != c.shape || not binding.node.exists()) {
			continue;
		}
		if (toast::VoxelPart* part = partOf(binding)) {
			++part->revision;
			binding.source_revision = part->revision;
			binding.node->recordDamage(removed, removed_sum, part->origin);
		} else {
			++binding.node->m_revision;
			binding.source_revision = binding.node->revision();
			binding.node->recordDamage(removed, removed_sum);
		}
		if (data->solid_voxel_count == 0) {
			noteVoxelShapeEmptied(c.shape);
		}
		break;
	}

	if (body->type == BodyType::dynamic_body) {
		if (volume.solidVoxelCount() == 0) {
			retireVoxelBody(shape->owner);
		} else if (not debrisIfSmall(c.shape)) {
			rebuildMassProperties(shape->owner);
		}
	}

	unlockSleep(shape->owner);

	// crater in world space
	const float reach = craterMaxRadius(crater) + glm::length(crater.end - crater.start);
	const AABB crater_bounds {
	  .min = c.world_center - glm::vec3(reach),
	  .max = c.world_center + glm::vec3(reach),
	};
	wakeBodiesInBounds(crater_bounds);

	if (not unglued.pieces.empty()) {
		breakPieces(
		    c.shape, unglued, true, [&](const DetachedComponent&) -> std::optional<FragmentPush> { return c.push; }, crater_bounds
		);
	}
}

void Simulator::wakeBodiesInBounds(const AABB& bounds, bool exact) {
	ZoneScopedN("physics::WakeBodiesInBounds");

	for (const ShapeID shape_id : m_broad_phase.queryBounds(bounds)) {
		const Shape* shape = tryGetShape(shape_id);
		if (shape == nullptr) {
			continue;
		}
		const Body* body = tryGetBody(shape->owner);
		if (exact && body != nullptr && not worldShapeBounds(*body, *shape).overlaps(bounds)) {
			continue;
		}
		if (body != nullptr && body->sleep_locked) {
			unlockSleep(shape->owner);
		} else {
			wakeBody(shape->owner);
		}
	}
}

void Simulator::recheckNeighborsOf(BodyID id) {
	const Body* body = tryGetBody(id);
	if (body == nullptr) {
		return;
	}

	AABB bounds {.min = glm::vec3(std::numeric_limits<float>::max()), .max = glm::vec3(std::numeric_limits<float>::lowest())};
	for (const ShapeSlot& slot : m_shapes) {
		if (slot.occupied && slot.shape.owner == id) {
			const AABB shape_bounds = worldShapeBounds(*body, slot.shape);
			bounds.min = glm::min(bounds.min, shape_bounds.min);
			bounds.max = glm::max(bounds.max, shape_bounds.max);
		}
	}
	if (bounds.min.x > bounds.max.x) {
		return;
	}

	for (const ShapeID shape_id : m_broad_phase.queryBounds(bounds.expanded(tunables().broadphase_fat_margin))) {
		const Shape* shape = tryGetShape(shape_id);
		Body* neighbor = shape != nullptr ? tryGetBody(shape->owner) : nullptr;
		if (neighbor != nullptr && neighbor->type == BodyType::dynamic_body && not neighbor->awake) {
			neighbor->asleep_seconds = k_support_check_now;
		}
	}
}

void Simulator::damageArea(const AreaDamage& damage) {
	ZoneScopedN("physics::DamageArea");

	if (not mainThreadMutationAllowed()) {
		return;
	}
	if (not std::isfinite(damage.fracture_radius) || damage.fracture_radius <= 0.0f || not std::isfinite(damage.energy_density) ||
	    damage.energy_density <= 0.0f) {
		return;
	}

	const AABB bounds {
	  .min = damage.point - glm::vec3(damage.fracture_radius), .max = damage.point + glm::vec3(damage.fracture_radius)
	};
	for (const ShapeID shape_id : m_broad_phase.queryBounds(bounds)) {
		const Shape* shape = tryGetShape(shape_id);
		if (shape == nullptr || shape->type != ShapeType::voxel || not shape->enabled) {
			continue;
		}

		std::optional<FragmentPush> push = damage.push;
		if (push.has_value() && not push->point.has_value()) {
			push->point = damage.point;
		}
		recordDamage(
		    DamageCommand {
		      .shape = shape_id,
		      .world_center = damage.point,
		      .fracture_radius = damage.fracture_radius,
		      .energy_density = damage.energy_density,
		      .direction = damage.direction,
		      .max_hardness = damage.max_hardness,
		      .push = push,
		    }
		);
	}
}

auto Simulator::explode(const ExplosionDamage& explosion) -> uint32_t {
	ZoneScopedN("physics::Explode");

	if (not mainThreadMutationAllowed()) {
		return 0;
	}
	if (not std::isfinite(explosion.force) || explosion.force <= 0.0f || not std::isfinite(glm::length(explosion.point)) ||
	    not std::isfinite(explosion.max_radius) || explosion.max_radius <= 0.0f) {
		return 0;
	}

	const float max_radius = explosion.max_radius;
	const AABB bounds {.min = explosion.point - glm::vec3(max_radius), .max = explosion.point + glm::vec3(max_radius)};

	// debris already in the air, same pressure as the bodies below get
	m_debris_pushes.push_back(
	    DebrisPush {
	      .point = explosion.point,
	      .radius = max_radius,
	      .pressure = k_joules_per_kilojoule * explosion.force,
	      .falloff = explosion.falloff,
	      .max_speed = tunables().explosion_max_speed,
	      .duration = static_cast<float>(Accumulator::fixedDelta()),
	    }
	);

	uint32_t moved = 0;
	std::vector<BodyID> pushed;
	for (const ShapeID shape_id : m_broad_phase.queryBounds(bounds)) {
		const Shape* shape = tryGetShape(shape_id);
		if (shape == nullptr || not shape->enabled) {
			continue;
		}

		const BodyID owner = shape->owner;
		if (shape->type == ShapeType::voxel) {
			moved += explodeShape(shape_id, explosion);
			// add impulseeeeeeeee
			shape = tryGetShape(shape_id);
			if (shape == nullptr || not shape->enabled || shape->owner != owner) {
				continue;
			}
		}

		const Body* body = tryGetBody(owner);
		if (body == nullptr || not body->enabled || body->type != BodyType::dynamic_body ||
		    std::ranges::find(pushed, owner) != pushed.end()) {
			continue;
		}
		const glm::vec3 offset = body->worldCenterOfMass() - explosion.point;
		const float distance = glm::length(offset);
		if (distance > max_radius) {
			continue;
		}
		pushed.push_back(owner);
		const glm::vec3 away = distance > 1.0e-4f ? offset / distance : glm::vec3 {0.0f, 0.0f, 1.0f};
		// pressure on the average side of the shape for one step
		const glm::vec3 size = glm::max(worldShapeBounds(*body, *shape).max - worldShapeBounds(*body, *shape).min, glm::vec3(0.0f));
		const float area = ((size.x * size.y) + (size.y * size.z) + (size.z * size.x)) / 3.0f;
		const float pressure =
		    k_joules_per_kilojoule * explosionDensityAt(explosion.force, std::max(distance, 0.5f), explosion.falloff);
		const float impulse = pressure * area * static_cast<float>(Accumulator::fixedDelta());
		pushBody(owner, body->worldCenterOfMass(), away, tunables().explosion_max_speed, impulse);
	}
	return moved;
}

auto Simulator::shootVoxel(
    const glm::vec3& origin, const glm::vec3& direction, float max_distance, float energy_density, float fracture_radius,
    const std::optional<FragmentPush>& push, Hardness max_hardness
) -> bool {
	ZoneScopedN("physics::ShootVoxel");

	if (not mainThreadMutationAllowed()) {
		return false;
	}
	if (not std::isfinite(max_distance) || max_distance <= 0.0f || not std::isfinite(energy_density)) {
		return false;
	}

	const float length = glm::length(direction);
	if (not std::isfinite(length) || length <= 1.0e-6f) {
		return false;
	}
	const glm::vec3 dir = direction / length;
	const std::optional<VoxelRayHit> hit = marchVoxelRay(origin, dir, max_distance);
	if (not hit.has_value()) {
		return false;
	}

	const glm::vec3 hit_point = origin + dir * hit->distance;
	// at least the voxel it lands on
	const float final_radius =
	    std::isfinite(fracture_radius) ? std::max(fracture_radius, 0.5f * voxel::k_voxel_size) : 0.5f * voxel::k_voxel_size;

	std::optional<FragmentPush> chunk_push = push;
	if (chunk_push.has_value()) {
		chunk_push->point = hit_point;
	}

	recordDamage(
	    DamageCommand {
	      .shape = hit->shape,
	      .world_center = hit_point,
	      .fracture_radius = final_radius,
	      .energy_density = energy_density,
	      .direction = dir,
	      .max_hardness = max_hardness,
	      .push = chunk_push,
	    }
	);
	return true;
}

auto Simulator::cutVoxel(
    const glm::vec3& origin, const glm::vec3& direction, float max_distance, float energy_density, float radius, float depth,
    Hardness max_hardness
) -> uint32_t {
	ZoneScopedN("physics::CutVoxel");

	if (not mainThreadMutationAllowed()) {
		return 0;
	}
	if (not std::isfinite(max_distance) || max_distance <= 0.0f || not std::isfinite(energy_density) || not std::isfinite(radius) ||
	    radius < 0.0f || not std::isfinite(depth) || depth <= 0.0f) {
		return 0;
	}

	const float length = glm::length(direction);
	if (not std::isfinite(length) || length <= 1.0e-6f) {
		return 0;
	}
	const glm::vec3 dir = direction / length;
	const std::optional<VoxelRayHit> hit = marchVoxelRay(origin, dir, max_distance);
	if (not hit.has_value()) {
		return 0;
	}

	const glm::vec3 start = origin + dir * hit->distance;
	const SmashVolume tube {.axis_start = start, .axis_end = start, .sweep = dir * depth, .reach = radius, .touching = true};
	return smashShape(hit->shape, tube, CapsuleSmash {.energy_density = energy_density, .max_hardness = max_hardness}, false);
}

auto Simulator::smashCapsule(
    const CapsuleShape& capsule, const glm::vec3& position, const glm::quat& rotation, const glm::vec3& sweep,
    const CapsuleSmash& smash
) -> uint32_t {
	ZoneScopedN("physics::SmashCapsule");

	if (not mainThreadMutationAllowed()) {
		return 0;
	}
	const bool valid_capsule = std::isfinite(capsule.radius) && capsule.radius > 0.0f && std::isfinite(capsule.height) &&
	                           capsule.height >= 2.0f * capsule.radius;
	if (not valid_capsule || not std::isfinite(glm::length(sweep)) || not std::isfinite(smash.energy_density) ||
	    not std::isfinite(smash.force)) {
		return 0;
	}

	const Body probe {.type = BodyType::kinematic_body, .position = position, .rotation = rotation};
	const _detail::WorldCapsule world = _detail::worldCapsule(probe, capsule);
	glm::vec3 up = world.point_b - world.point_a;
	const float up_length = glm::length(up);
	up = up_length > 1.0e-6f ? up / up_length : rotation * glm::vec3 {0.0f, 0.0f, 1.0f};

	const SmashVolume volume {
	  .axis_start = world.point_a,
	  .axis_end = world.point_b,
	  .sweep = sweep,
	  .reach = capsule.radius + k_voxel_half_diagonal,
	  .up = up,
	  .floor = std::min(glm::dot(world.point_a, up), glm::dot(world.point_a + sweep, up)) - capsule.radius,
	};

	const auto [low, high] = volume.bounds();
	uint32_t moved = 0;
	for (const ShapeID shape_id : m_broad_phase.queryBounds(AABB {.min = low, .max = high})) {
		const Shape* shape = tryGetShape(shape_id);
		if (shape == nullptr || shape->type != ShapeType::voxel || not shape->enabled) {
			continue;
		}
		moved += smashShape(shape_id, volume, smash, true);
	}
	return moved;
}

auto Simulator::smashShape(ShapeID shape_id, const SmashVolume& volume, const CapsuleSmash& smash, bool chunks) -> uint32_t {
	const Shape* shape = tryGetShape(shape_id);
	VoxelShapeData* data = shape != nullptr ? tryGetVoxelData(shape->voxel.data) : nullptr;
	const Body* body = shape != nullptr ? tryGetBody(shape->owner) : nullptr;
	if (data == nullptr || data->volume == nullptr || body == nullptr) {
		return 0;
	}

	// into the space of the volume
	const glm::quat inverse_body = glm::inverse(body->rotation);
	const glm::quat inverse_local = glm::inverse(shape->voxel.local_rotation);
	const auto to_point = [&](const glm::vec3& world) {
		return inverse_local * ((inverse_body * (world - body->position)) - shape->voxel.local_center);
	};
	const auto to_direction = [&](const glm::vec3& world) { return inverse_local * (inverse_body * world); };

	SmashVolume local = volume;
	local.axis_start = to_point(volume.axis_start);
	local.axis_end = to_point(volume.axis_end);
	local.sweep = to_direction(volume.sweep);
	local.up = to_direction(volume.up);
	local.floor = glm::dot(to_point(volume.up * volume.floor), local.up);

	SmashPieces picked;
	{
		std::scoped_lock voxel_lock {voxelDataMutex()};
		picked = collectSmashPieces(*data->volume, data->palette, data->materials, local, smash.energy_density, smash.max_hardness);
	}

	const float direction_length = glm::length(smash.direction);
	const float dt = static_cast<float>(Accumulator::fixedDelta());
	const auto [low, high] = volume.bounds();
	return breakPieces(
	    shape_id,
	    picked,
	    chunks,
	    [&](const DetachedComponent& piece) -> std::optional<FragmentPush> {
		    if (not(direction_length > 1.0e-6f)) {
			    return std::nullopt;
		    }
		    return FragmentPush {
		      .direction = smash.direction / direction_length,
		      .speed = smash.max_speed,
		      .max_impulse = smash.force * dt * static_cast<float>(piece.voxel_count),
		    };
	    },
	    AABB {.min = low, .max = high}
	);
}

auto Simulator::explodeShape(ShapeID shape_id, const ExplosionDamage& explosion) -> uint32_t {
	ZoneScopedN("physics::ExplodeShape");

	const Shape* shape = tryGetShape(shape_id);
	VoxelShapeData* data = shape != nullptr ? tryGetVoxelData(shape->voxel.data) : nullptr;
	const Body* body = shape != nullptr ? tryGetBody(shape->owner) : nullptr;
	if (data == nullptr || data->volume == nullptr || body == nullptr) {
		return 0;
	}

	const glm::vec3 local_point = glm::inverse(shape->voxel.local_rotation) *
	                              ((glm::inverse(body->rotation) * (explosion.point - body->position)) - shape->voxel.local_center);
	const uint32_t solid_before = data->solid_voxel_count;
	const uint64_t seed = fractureSeed(BodyID {}, shape_id, local_point, m_tick_index);

	struct BrickMask {
		glm::ivec3 brick {0};
		voxel::BrickOccupancy mask {};
	};

	std::vector<DebrisVoxel> debris_voxels;
	std::unordered_map<uint64_t, BrickMask> debris_bricks;
	std::unordered_map<uint64_t, std::unordered_map<uint64_t, BrickMask>> chunk_cells;
	glm::vec3 debris_index_sum {0.0f};
	glm::vec3 chunk_index_sum {0.0f};
	uint32_t chunk_voxels = 0;
	float debris_energy = 0.0f;
	float reach = 0.0f;

	{
		std::scoped_lock voxel_lock {voxelDataMutex()};
		ZoneNamedN(scan_zone, "physics::ExplodeShape::Scan", true);    // NOLINT
		const voxel::Volume& volume = *data->volume;
		const voxel::MaterialLibrary& materials = data->materials;
		if (materials.materials.empty()) {
			return 0;
		}
		reach = explosionReach(
		    explosion.force, explosion.falloff, weakestToughness(materials, explosion.max_hardness), explosion.max_radius
		);
		if (not(reach > 0.0f)) {
			return 0;
		}

		const std::optional<voxel::PhysicalMaterial> hit = hitMaterial(volume, data->palette, materials, local_point, reach);
		const FractureValues profile = hit.has_value() ? hit->fracture_profile.unpack() : FractureValues {};
		Crater edge {.start = local_point, .end = local_point, .radius = reach, .seed = seed};
		if (hit.has_value()) {
			edge.edge_noise = std::clamp(profile.edge_noise, 0.0f, k_max_edge_noise);
			edge.edge_noise_scale = std::max(profile.edge_noise_scale, 0.0f) * voxel::k_voxel_size;
			edge.edge_lobes = std::clamp(profile.edge_lobes, 0.0f, k_max_edge_noise);
		}
		const bool cracks_around = hit.has_value() && patternShatters(hit->fracture_pattern);
		const float band_width = cracks_around ? std::max(tunables().explosion_shatter_width, 0.0f) : 0.0f;
		const float scan = craterMaxRadius(edge) * ((reach + band_width) / reach);

		const glm::ivec3 voxel_dims = glm::ivec3(volume.voxelDims());
		glm::ivec3 first = glm::ivec3(glm::floor((local_point - glm::vec3(scan)) / voxel::k_voxel_size));
		glm::ivec3 last = glm::ivec3(glm::ceil((local_point + glm::vec3(scan)) / voxel::k_voxel_size)) - 1;
		first = glm::clamp(first, glm::ivec3(0), voxel_dims - 1);
		last = glm::clamp(last, glm::ivec3(0), voxel_dims - 1);
		if (first.x > last.x || first.y > last.y || first.z > last.z) {
			return 0;
		}

		// Voronoi
		const float chunk_size = hit.has_value() && cracks_around
		                             ? std::min(tunables().explosion_chunk_size, profile.shatter_cell_size)
		                             : tunables().explosion_chunk_size;
		const float cell_size = std::max(chunk_size, 2.0f * voxel::k_voxel_size);
		const float crack_gap = crackThickness();
		const float debris_ratio = std::max(tunables().explosion_debris_ratio, 1.0f);
		const float release = hit.has_value() ? std::clamp(profile.shatter_release, 0.0f, 1.0f) : 0.0f;
		const uint64_t jitter_seed = streamSeed(seed, FractureStream::shatter_points);
		const uint64_t release_seed = streamSeed(seed, FractureStream::granular);
		const auto released = [&](const glm::ivec3& cell) { return hash01(release_seed, cell) < release; };
		constexpr uint64_t k_coarse_bit = 1ull << 63;
		const auto cell_key = [](const glm::ivec3& cell, bool coarse) {
			return voxelKey(cell + glm::ivec3(1 << 19)) | (coarse ? k_coarse_bit : 0ull);
		};

		// seed points in a flat grid over the scan box
		struct SeedGrid {
			float size = 0.0f;
			uint64_t seed = 0;
			glm::ivec3 low {0};
			glm::ivec3 dims {0};
			std::vector<glm::vec3> points;
			std::vector<uint8_t> ready;
		};

		const auto make_seed_grid = [&](float size, uint64_t level_seed) {
			SeedGrid grid {.size = size, .seed = level_seed};
			grid.low = glm::ivec3(glm::floor(((glm::vec3 {first} + 0.5f) * voxel::k_voxel_size) / size)) - 1;
			const glm::ivec3 high = glm::ivec3(glm::floor(((glm::vec3 {last} + 0.5f) * voxel::k_voxel_size) / size)) + 1;
			grid.dims = high - grid.low + 1;
			const size_t count = static_cast<size_t>(grid.dims.x) * static_cast<size_t>(grid.dims.y) * static_cast<size_t>(grid.dims.z);
			grid.points.resize(count);
			grid.ready.assign(count, 0);
			return grid;
		};
		SeedGrid fine_seeds = make_seed_grid(cell_size, jitter_seed);
		SeedGrid coarse_seeds = make_seed_grid(2.0f * cell_size, jitter_seed + 8);
		const auto seed_point = [](SeedGrid& grid, const glm::ivec3& cell) -> const glm::vec3& {
			const glm::ivec3 i = cell - grid.low;
			const size_t index = (((static_cast<size_t>(i.z) * static_cast<size_t>(grid.dims.y)) + static_cast<size_t>(i.y)) *
			                      static_cast<size_t>(grid.dims.x)) +
			                     static_cast<size_t>(i.x);
			if (grid.ready[index] == 0) {
				grid.ready[index] = 1;
				const glm::vec3 jitter {
				  0.2f + (0.6f * hash01(grid.seed + 1, cell)),
				  0.2f + (0.6f * hash01(grid.seed + 2, cell)),
				  0.2f + (0.6f * hash01(grid.seed + 3, cell)),
				};
				grid.points[index] = (glm::vec3(cell) + jitter) * grid.size;
			}
			return grid.points[index];
		};

		// everything that depends on the material
		struct ExplodedMaterial {
			const voxel::PhysicalMaterial* material = nullptr;
			float crack_reach = 0.0f;
			bool breakable = false;
		};

		std::array<ExplodedMaterial, voxel::k_palette_size> exploded_materials {};
		for (uint32_t index = 0; index < voxel::k_palette_size; ++index) {
			const voxel::PhysicalMaterial& material =
			    materials.materials[voxel::resolveMaterialIndex(data->palette, materials, static_cast<uint8_t>(index))];
			const float hole =
			    material.toughness > 0.0f ? std::pow(explosion.force / material.toughness, 1.0f / explosion.falloff) : reach;
			exploded_materials[index] = {
			  .material = &material,
			  .crack_reach = std::min(hole, reach) + band_width,
			  .breakable = material.breakableBy(explosion.max_hardness),
			};
		}

		const auto brick_dim = static_cast<int32_t>(voxel::k_brick_dim);
		const glm::ivec3 first_brick = voxel::brickOf(first);
		const glm::ivec3 last_brick = voxel::brickOf(last);
		const auto mark = [&](BrickMask& entry, const glm::ivec3& v, const glm::ivec3& brick) {
			entry.brick = brick;
			const glm::ivec3 local = v - (brick * brick_dim);
			voxel::setSolid(
			    entry.mask, static_cast<uint32_t>(local.x), static_cast<uint32_t>(local.y), static_cast<uint32_t>(local.z), true
			);
		};

		for (int32_t bz = first_brick.z; bz <= last_brick.z; ++bz) {
			for (int32_t by = first_brick.y; by <= last_brick.y; ++by) {
				for (int32_t bx = first_brick.x; bx <= last_brick.x; ++bx) {
					const glm::ivec3 brick {bx, by, bz};
					const voxel::BrickOccupancy* occupancy = volume.occupancyPointer(brick);
					if (occupancy == nullptr) {
						continue;
					}

					const glm::ivec3 brick_first = glm::max(first, brick * brick_dim);
					const glm::ivec3 brick_last = glm::min(last, (brick * brick_dim) + (brick_dim - 1));
					const glm::vec3 to_box =
					    glm::clamp(
					        local_point, glm::vec3(brick_first) * voxel::k_voxel_size, glm::vec3(brick_last + 1) * voxel::k_voxel_size
					    ) -
					    local_point;
					if (glm::dot(to_box, to_box) > scan * scan) {
						continue;
					}

					const voxel::BrickEntry entry = volume.entryAt(brick);
					const bool uniform = entry.tag() == voxel::BrickTag::uniform;
					if (uniform && not exploded_materials[entry.payload()].breakable) {
						continue;
					}
					const uint8_t* brick_material = uniform ? nullptr : std::as_const(*volume.pool()).material(entry.payload()).data();

					BrickMask* brick_debris = nullptr;
					BrickMask* chunk_mask = nullptr;
					uint64_t chunk_mask_key = 0;
					for (int32_t z = brick_first.z; z <= brick_last.z; ++z) {
						for (int32_t y = brick_first.y; y <= brick_last.y; ++y) {
							for (int32_t x = brick_first.x; x <= brick_last.x; ++x) {
								const glm::ivec3 v {x, y, z};
								const glm::ivec3 local = v - (brick * brick_dim);
								if (not voxel::isSolid(
								        *occupancy, static_cast<uint32_t>(local.x), static_cast<uint32_t>(local.y), static_cast<uint32_t>(local.z)
								    )) {
									continue;
								}

								const glm::vec3 center = (glm::vec3 {v} + 0.5f) * voxel::k_voxel_size;
								const glm::vec3 from_point = center - local_point;
								const float distance_squared = glm::dot(from_point, from_point);
								if (distance_squared > scan * scan) {
									continue;
								}

								const uint8_t palette_index =
								    uniform ? static_cast<uint8_t>(entry.payload())
										        : brick_material[voxel::localIndex(
								                  static_cast<uint32_t>(local.x), static_cast<uint32_t>(local.y), static_cast<uint32_t>(local.z)
								              )];
								const ExplodedMaterial& exploded = exploded_materials[palette_index];
								if (not exploded.breakable) {
									continue;
								}
								const voxel::PhysicalMaterial& material = *exploded.material;

								const float distance = std::sqrt(distance_squared);
								const float edge_radius = craterRadiusAt(edge, center);
								const float reached = distance * (reach / std::max(edge_radius, 1.0e-4f));
								const float density = explosionDensityAt(explosion.force, reached, explosion.falloff);
								const bool broken = density >= material.toughness && reached <= reach;
								// cracks just past the hole
								if (not broken && not(reached <= exploded.crack_reach)) {
									continue;
								}

								bool debris = broken && (material.toughness > 0.0f ? density >= debris_ratio * material.toughness : true);
								glm::ivec3 chunk {0};
								bool coarse = false;
								if (not debris) {
									coarse = broken && reached > 0.5f * reach;
									SeedGrid& seeds = coarse ? coarse_seeds : fine_seeds;
									const glm::ivec3 home = glm::ivec3(glm::floor(center / seeds.size));
									// squared distances until the two nearest are known
									float nearest = std::numeric_limits<float>::max();
									float second = nearest;
									glm::ivec3 next {0};
									for (int32_t dz = -1; dz <= 1; ++dz) {
										for (int32_t dy = -1; dy <= 1; ++dy) {
											for (int32_t dx = -1; dx <= 1; ++dx) {
												const glm::ivec3 cell = home + glm::ivec3 {dx, dy, dz};
												const glm::vec3 offset = center - seed_point(seeds, cell);
												const float d = glm::dot(offset, offset);
												if (d < nearest) {
													second = nearest;
													next = chunk;
													nearest = d;
													chunk = cell;
												} else if (d < second) {
													second = d;
													next = cell;
												}
											}
										}
									}

									// the hole needs no cracks
									if (not broken) {
										const bool loose = released(chunk);
										if (std::sqrt(second) - std::sqrt(nearest) < crack_gap) {
											if (not(loose || released(next))) {
												continue;
											}
											debris = true;
										} else if (not loose) {
											continue;
										}
									}
								}

								if (debris) {
									if (brick_debris == nullptr) {
										brick_debris = &debris_bricks[voxelKey(brick)];
									}
									mark(*brick_debris, v, brick);
									debris_voxels.push_back({.voxel = v, .material = palette_index});
									debris_index_sum += glm::vec3(v);
									debris_energy += std::max(density - material.toughness, 0.0f) * k_voxel_volume;
								} else {
									const uint64_t key = cell_key(chunk, coarse);
									if (chunk_mask == nullptr || key != chunk_mask_key) {
										chunk_mask = &chunk_cells[key][voxelKey(brick)];
										chunk_mask_key = key;
									}
									mark(*chunk_mask, v, brick);
									chunk_index_sum += glm::vec3(v);
									++chunk_voxels;
								}
							}
						}
					}
				}
			}
		}
	}

	if (debris_voxels.empty() && chunk_voxels == 0) {
		return 0;
	}

	constexpr float k_explosion_debris_share = 0.2f;
	if (not debris_voxels.empty()) {
		ZoneNamedN(debris_zone, "physics::ExplodeShape::Debris", true);    // NOLINT
		const DebrisBlast blast {
		  .start = local_point,
		  .end = local_point,
		  .energy = debris_energy * k_explosion_debris_share,
		  .max_speed = tunables().explosion_max_speed,
		};
		emitDebris(shape_id, debris_voxels, &blast, nullptr, seed);
		for (const auto& [key, entry] : debris_bricks) {
			shape = tryGetShape(shape_id);
			data = shape != nullptr ? tryGetVoxelData(shape->voxel.data) : nullptr;
			if (data == nullptr || data->volume == nullptr) {
				break;
			}
			DetachedComponent piece {.component = 0, .voxel_count = voxel::popCount(entry.mask)};
			piece.pieces.push_back(voxel::BrickPiece {.brick = entry.brick, .voxels = entry.mask, .component = 0});
			clearFragmentFromSource(shape_id, *data, *data->volume, piece);
		}
	}

	const AABB bounds {.min = explosion.point - glm::vec3(reach), .max = explosion.point + glm::vec3(reach)};
	{
		ZoneNamedN(chunks_zone, "physics::ExplodeShape::Chunks", true);    // NOLINT
		SmashPieces chunks;
		chunks.index_sum = chunk_index_sum;
		chunks.voxels = chunk_voxels;
		for (const auto& [cell, bricks] : chunk_cells) {
			DetachedComponent piece;
			piece.component = static_cast<uint32_t>(chunks.pieces.size());
			for (const auto& [key, entry] : bricks) {
				piece.voxel_count += voxel::popCount(entry.mask);
				piece.pieces.push_back(voxel::BrickPiece {.brick = entry.brick, .voxels = entry.mask, .component = piece.component});
			}
			chunks.pieces.push_back(std::move(piece));
		}
		breakPieces(
		    shape_id,
		    chunks,
		    true,
		    [&](const DetachedComponent& piece) -> std::optional<FragmentPush> { return explosionPush(shape_id, piece, explosion); },
		    bounds,
		    tunables().explosion_max_fragments
		);
	}

	shape = tryGetShape(shape_id);
	data = shape != nullptr ? tryGetVoxelData(shape->voxel.data) : nullptr;
	if (data == nullptr) {
		return solid_before;
	}
	data->connectivity_dirty = true;
	m_connectivity_scan_needed = true;
	if (not debris_voxels.empty()) {
		recordVoxelDamage(shape_id, static_cast<uint32_t>(debris_voxels.size()), debris_index_sum);
	}
	unlockSleep(shape->owner);
	wakeBodiesInBounds(bounds);

	const uint32_t solid_after = data->solid_voxel_count;
	return solid_before - std::min(solid_before, solid_after);
}

auto Simulator::explosionPush(ShapeID shape_id, const DetachedComponent& piece, const ExplosionDamage& explosion)
    -> std::optional<FragmentPush> {
	const Shape* shape = tryGetShape(shape_id);
	const Body* body = shape != nullptr ? tryGetBody(shape->owner) : nullptr;
	if (body == nullptr) {
		return std::nullopt;
	}

	glm::vec3 index_sum {0.0f};
	uint32_t count = 0;
	for (const voxel::BrickPiece& brick_piece : piece.pieces) {
		const glm::ivec3 base = brick_piece.brick * static_cast<int32_t>(voxel::k_brick_dim);
		for (uint32_t i = 0; i < voxel::k_brick_voxel_count; ++i) {
			const voxel::BrickCoord coord = voxel::localFromIndex(i);
			if (voxel::isSolid(brick_piece.voxels, coord.x, coord.y, coord.z)) {
				index_sum += glm::vec3(base) + glm::vec3(coord.x, coord.y, coord.z);
				++count;
			}
		}
	}
	if (count == 0) {
		return std::nullopt;
	}

	const glm::vec3 local_center = ((index_sum / static_cast<float>(count)) + 0.5f) * voxel::k_voxel_size;
	const glm::vec3 lattice_origin = body->position + (body->rotation * shape->voxel.local_center);
	const glm::vec3 world_center = lattice_origin + (body->rotation * (shape->voxel.local_rotation * local_center));
	const glm::vec3 offset = world_center - explosion.point;
	const float distance = glm::length(offset);

	// pressure on the side of the piece facing the blast
	const float area = std::pow(static_cast<float>(count), 2.0f / 3.0f) * voxel::k_voxel_size * voxel::k_voxel_size;
	const float pressure =
	    k_joules_per_kilojoule * explosionDensityAt(explosion.force, std::max(distance, 0.5f), explosion.falloff);
	return FragmentPush {
	  .point = explosion.point,
	  .direction = distance > 1.0e-4f ? offset / distance : glm::vec3 {0.0f, 0.0f, 1.0f},
	  .speed = tunables().explosion_max_speed,
	  .max_impulse = pressure * area * static_cast<float>(Accumulator::fixedDelta()),
	};
}

auto Simulator::breakPieces(
    ShapeID shape_id, SmashPieces& picked, bool chunks,
    const std::function<std::optional<FragmentPush>(const DetachedComponent&)>& push_for, const AABB& wake_bounds,
    uint32_t max_spawns
) -> uint32_t {
	ZoneScopedN("physics::BreakPieces");
	const Shape* shape = tryGetShape(shape_id);
	VoxelShapeData* data = shape != nullptr ? tryGetVoxelData(shape->voxel.data) : nullptr;
	if (data == nullptr || picked.pieces.empty()) {
		return 0;
	}
	const uint32_t solid_before = data->solid_voxel_count;
	const size_t spawn_cap = max_spawns != 0 ? max_spawns : tunables().max_fragment_spawns_per_step;

	std::ranges::sort(picked.pieces, std::greater {}, &DetachedComponent::voxel_count);

	std::vector<glm::ivec3> carved_bricks;
	size_t flown = 0;
	for (const DetachedComponent& piece : picked.pieces) {
		const bool may_fly = chunks && flown < spawn_cap && piece.voxel_count >= tunables().min_fragment_voxels;
		if (may_fly) {
			const std::optional<FragmentPush> push = push_for(piece);
			const size_t before = m_fragments.size();
			if (spawnFragmentBody(shape_id, piece, push.has_value() ? &*push : nullptr, &carved_bricks) &&
			    m_fragments.size() > before) {
				++flown;
				continue;
			}
		}

		const bool wanted_body = chunks && piece.voxel_count >= tunables().min_fragment_voxels;
		if (piece.voxel_count < tunables().min_fragment_voxels || wanted_body) {
			const std::optional<FragmentPush> debris_push = push_for(piece);
			emitComponentDebris(shape_id, piece, debris_push.has_value() ? &*debris_push : nullptr);
		}

		shape = tryGetShape(shape_id);
		data = shape != nullptr ? tryGetVoxelData(shape->voxel.data) : nullptr;
		if (data != nullptr && data->volume != nullptr) {
			clearFragmentFromSource(shape_id, *data, *data->volume, piece, nullptr, &carved_bricks);
		}
	}

	shape = tryGetShape(shape_id);
	data = shape != nullptr ? tryGetVoxelData(shape->voxel.data) : nullptr;
	if (data != nullptr && data->volume != nullptr && not carved_bricks.empty()) {
		finishSourceCarve(shape_id, *data, *data->volume, carved_bricks);
		shape = tryGetShape(shape_id);
		data = shape != nullptr ? tryGetVoxelData(shape->voxel.data) : nullptr;
	}
	if (data == nullptr) {
		return 0;
	}

	data->connectivity_dirty = true;
	m_connectivity_scan_needed = true;

	const uint32_t moved = solid_before - std::min(solid_before, data->solid_voxel_count);
	if (moved > 0) {
		recordVoxelDamage(shape_id, moved, picked.index_sum);
	}
	unlockSleep(shape->owner);

	wakeBodiesInBounds(wake_bounds);
	return moved;
}

auto Simulator::runConnectivityAnalysis() -> std::vector<ConnectivityResult> {
	if (not m_connectivity_scan_needed) {
		m_profile.connectivity_jobs = 0;
		m_profile.connectivity_jobs_dispatched = 0;
		m_profile.connectivity_shapes_waiting = 0;
		return {};
	}
	ZoneScopedN("physics::ConnectivityAnalysis");

	struct PendingJob {
		ShapeID shape;
		uint32_t revision;
		std::future<voxel::Connectivity> future;
	};

	std::vector<PendingJob> pending;

	std::scoped_lock voxel_lock {voxelDataMutex()};

	// A rotating start point so a sustained overload does not always starve the same high index shapes
	const size_t shape_count = m_shapes.size();
	for (size_t scanned = 0, index = shape_count == 0 ? 0 : m_connectivity_cursor % shape_count;
	     scanned < shape_count && pending.size() < tunables().max_connectivity_jobs_per_tick;
	     ++scanned, index = (index + 1) % shape_count) {
		const ShapeSlot& slot = m_shapes[index];
		if (not slot.occupied || slot.shape.type != ShapeType::voxel) {
			continue;
		}

		auto* data = tryGetVoxelData(slot.shape.voxel.data);
		if (not data || not data->connectivity_dirty) {
			continue;
		}

		auto* volume = data->volume;
		if (volume == nullptr) {
			continue;
		}

		ShapeID id {.slot = static_cast<uint32_t>(index), .generation = slot.generation};
		uint32_t revision = data->surface_revision;
		data->connectivity_dirty = false;
		if (data->connectivity_cache == nullptr) {
			data->connectivity_cache = std::make_unique<voxel::ConnectivityCache>();
		}
		// The voxel lock is held until every job is awaited below so the cache and the volume stay put
		voxel::ConnectivityCache* cache = data->connectivity_cache.get();

		// clang-format off
		pending.emplace_back(PendingJob {
			.shape = id,
			.revision = revision,
			.future = toast::ThreadPool::push([volume, cache] {
				ZoneScopedN("physics::ConnectivityBatch");    // NOLINT
				return voxel::analyseConnectivity(*volume, cache);
			})
		});
		// clang-format on

		m_connectivity_cursor = (index + 1) % shape_count;
	}
	m_connectivity_scan_needed = pending.size() >= tunables().max_connectivity_jobs_per_tick;
	m_profile.connectivity_jobs_dispatched = pending.size();

	ZoneValue(static_cast<uint64_t>(pending.size()));
	m_profile.connectivity_jobs = pending.size();

	std::vector<ConnectivityResult> results;
	results.reserve(pending.size());
	{
		ZoneScopedNC("physics::ConnectivityAwait", 0x202020);
		for (auto& p : pending) {
			auto c = p.future.get();
			const Shape* shape = tryGetShape(p.shape);
			VoxelShapeData* data = shape != nullptr && shape->type == ShapeType::voxel ? tryGetVoxelData(shape->voxel.data) : nullptr;
			if (data == nullptr || data->surface_revision != p.revision) {
				// The volume changed mid compute so this result no longer matches it
				if (data != nullptr) {
					data->connectivity_dirty = true;
					m_connectivity_scan_needed = true;
				}
				++m_profile.connectivity_jobs_stale;
				continue;
			}
			results.emplace_back(ConnectivityResult {.shape = p.shape, .connectivity = std::move(c)});
		}
	}

	m_profile.connectivity_shapes_waiting =
	    not m_connectivity_scan_needed ? 0 : static_cast<size_t>(std::ranges::count_if(m_shapes, [](const ShapeSlot& s) {
		    if (not s.occupied || s.shape.type != ShapeType::voxel) {
			    return false;
		    }
		    const auto* data = tryGetVoxelData(s.shape.voxel.data);
		    return data != nullptr && data->connectivity_dirty;
	    }));

	return results;
}

void Simulator::convertImpulsesToDamage(std::span<const SimulationIsland> islands) {
	ZoneScopedN("physics::ConvertImpulsesToDamage");

	// one patch per manifold
	struct ImpactPatch {
		BroadPhasePair pair;
		uint8_t normal_index = 0;
		ShapeID shape;
		BodyID source;
		glm::vec3 direction {};
		std::array<glm::vec3, 4> points {};
		uint8_t point_count = 0;
		float energy = 0.0f;
		float toughness = std::numeric_limits<float>::infinity();
	};

	std::vector<ImpactPatch> patches;
	const auto impact_hardness = static_cast<Hardness>(std::min(tunables().impact_max_hardness, static_cast<uint32_t>(k_hardest)));

	std::scoped_lock voxel_lock {voxelDataMutex()};

	for (const SimulationIsland& island : islands) {
		patches.clear();
		for (const Constraint& constraint : island.constraints) {
			const float impulse = constraint.accumulated_normal_impulse;
			if (not std::isfinite(impulse) || impulse <= 0.0f || not(constraint.normal_mass > 0.0f)) {
				continue;
			}

			const Shape* shape_a = tryGetShape(constraint.pair.a.shape);
			const Shape* shape_b = tryGetShape(constraint.pair.b.shape);
			if (shape_a == nullptr || shape_b == nullptr) {
				continue;
			}

			const bool voxel_is_a = shape_a->type == ShapeType::voxel;
			if (not voxel_is_a && shape_b->type != ShapeType::voxel) {
				continue;
			}

			const Shape& voxel_shape = voxel_is_a ? *shape_a : *shape_b;
			const ContactFeatureID feature = voxel_is_a ? constraint.feature_a : constraint.feature_b;
			const auto feature_type = static_cast<FeatureType>(feature.value >> 56);
			if (feature_type != FeatureType::voxel_face && feature_type != FeatureType::voxel_edge) {
				continue;
			}

			const VoxelShapeData* data = tryGetVoxelData(voxel_shape.voxel.data);
			if (data == nullptr || data->volume == nullptr) {
				continue;
			}

			const glm::ivec3 brick_dims = glm::ivec3(data->volume->brickDims());
			if (brick_dims.x <= 0 || brick_dims.y <= 0 || brick_dims.z <= 0) {
				continue;
			}
			const VoxelFeaturePayload payload = unpackVoxelFeature(feature);
			const auto slice = static_cast<uint32_t>(brick_dims.x * brick_dims.y);
			const glm::ivec3 brick {
			  static_cast<int32_t>(payload.slot % static_cast<uint32_t>(brick_dims.x)),
			  static_cast<int32_t>((payload.slot / static_cast<uint32_t>(brick_dims.x)) % static_cast<uint32_t>(brick_dims.y)),
			  static_cast<int32_t>(payload.slot / slice),
			};
			const voxel::BrickCoord local = voxel::localFromIndex(payload.local_index);
			const glm::ivec3 hit_voxel =
			    brick * static_cast<int32_t>(voxel::k_brick_dim) +
			    glm::ivec3(static_cast<int32_t>(local.x), static_cast<int32_t>(local.y), static_cast<int32_t>(local.z));

			const uint8_t palette_index = data->volume->materialAt(hit_voxel);
			if (palette_index == voxel::k_empty_palette_index) {
				continue;
			}

			const uint32_t material_index = voxel::resolveMaterialIndex(data->palette, data->materials, palette_index);
			const voxel::PhysicalMaterial& material = data->materials.materials[material_index];
			if (not material.breakableBy(impact_hardness)) {
				continue;
			}

			auto patch = std::ranges::find_if(patches, [&](const ImpactPatch& p) {
				return p.pair == constraint.pair && p.normal_index == constraint.normal_index;
			});
			if (patch == patches.end()) {
				patches.push_back(
				    ImpactPatch {
				      .pair = constraint.pair,
				      .normal_index = constraint.normal_index,
				      .shape = voxel_is_a ? constraint.pair.a.shape : constraint.pair.b.shape,
				      .source = voxel_is_a ? constraint.body_b : constraint.body_a,
				      // the normal points from a to b
				      .direction = voxel_is_a ? -constraint.normal : constraint.normal,
				    }
				);
				patch = std::prev(patches.end());
			}
			if (patch->point_count < patch->points.size()) {
				patch->points[patch->point_count++] = constraint.contact_point;
			}
			// kinetic energy the contact took out along its normal
			patch->energy += (impulse * impulse) / (2.0f * constraint.normal_mass);
			patch->toughness = std::min(patch->toughness, material.toughness);
		}

		for (const ImpactPatch& patch : patches) {
			if (patch.point_count == 0 || not std::isfinite(patch.energy)) {
				continue;
			}

			glm::vec3 centroid {0.0f};
			for (uint8_t i = 0; i < patch.point_count; ++i) {
				centroid += patch.points[i];
			}
			centroid /= static_cast<float>(patch.point_count);
			float spread = 0.0f;
			for (uint8_t i = 0; i < patch.point_count; ++i) {
				spread = std::max(spread, glm::length(patch.points[i] - centroid));
			}

			// the energy spreads into the material under the patch
			const float radius = std::max(spread, voxel::k_voxel_size);
			const float density = impactDensity(patch.energy, radius);
			if (density < patch.toughness) {
				continue;
			}

			recordDamage(
			    DamageCommand {
			      .shape = patch.shape,
			      .world_center = centroid,
			      .fracture_radius = radius,
			      .energy_density = density,
			      .direction = patch.direction,
			      .max_hardness = impact_hardness,
			      .source = patch.source,
			    }
			);
		}
	}
}

auto Simulator::tryGetBody(BodyID body) -> Body* {
	return valid(body) ? &m_bodies[body.slot].body : nullptr;
}

auto Simulator::tryGetBody(BodyID body) const -> const Body* {
	return valid(body) ? &m_bodies[body.slot].body : nullptr;
}

auto Simulator::findCachedContact(
    const BroadPhasePair& pair, uint8_t normal_index, ContactFeatureID feature_a, ContactFeatureID feature_b
) -> CachedContact* {
	const CachedManifoldKey key {.pair = pair, .normal_index = normal_index};
	const auto manifold = std::lower_bound(
	    m_cached_manifolds.begin(), m_cached_manifolds.end(), key, [](const CachedManifold& cached, CachedManifoldKey candidate) {
		    return cachedManifoldLess(cached, candidate);
	    }
	);
	if (manifold == m_cached_manifolds.end() || not cachedManifoldMatches(*manifold, key)) {
		return nullptr;
	}

	const size_t contact_count = std::min<size_t>(manifold->contact_count, manifold->contacts.size());
	const std::span<CachedContact> contacts(manifold->contacts.data(), contact_count);
	const auto contact = std::ranges::find_if(contacts, [feature_a, feature_b](const CachedContact& cached) {
		return cached.feature_a == feature_a && cached.feature_b == feature_b;
	});
	return contact != contacts.end() ? &*contact : nullptr;
}

auto Simulator::findCachedContact(
    const BroadPhasePair& pair, uint8_t normal_index, ContactFeatureID feature_a, ContactFeatureID feature_b
) const -> const CachedContact* {
	const CachedManifoldKey key {.pair = pair, .normal_index = normal_index};
	const auto manifold = std::lower_bound(
	    m_cached_manifolds.begin(), m_cached_manifolds.end(), key, [](const CachedManifold& cached, CachedManifoldKey candidate) {
		    return cachedManifoldLess(cached, candidate);
	    }
	);
	if (manifold == m_cached_manifolds.end() || not cachedManifoldMatches(*manifold, key)) {
		return nullptr;
	}

	const size_t contact_count = std::min<size_t>(manifold->contact_count, manifold->contacts.size());
	const std::span<const CachedContact> contacts(manifold->contacts.data(), contact_count);
	const auto contact = std::ranges::find_if(contacts, [feature_a, feature_b](const CachedContact& cached) {
		return cached.feature_a == feature_a && cached.feature_b == feature_b;
	});
	return contact != contacts.end() ? &*contact : nullptr;
}

auto Simulator::prepareConstraints(const std::vector<Manifold>& manifolds) -> std::vector<Constraint>& {
	ZoneScopedN("physics::PrepareConstraints");

	std::vector<const Manifold*>& active_manifolds = m_prepare_active_manifolds;
	active_manifolds.clear();
	active_manifolds.reserve(manifolds.size());
	size_t contact_count = 0;
	for (const Manifold& manifold : manifolds) {
		if (not shouldSolve(manifold)) {
			continue;
		}
		active_manifolds.push_back(&manifold);
		contact_count += std::min<size_t>(manifold.contact_count, manifold.contacts.size());
	}

	const size_t minimum_manifolds_per_job = tunables().min_manifolds_per_job;
	const size_t worker_count = std::max(toast::ThreadPool::workerCount(), static_cast<size_t>(1));
	const size_t maximum_job_count = worker_count * 3;
	const size_t job_count =
	    active_manifolds.empty()
	        ? 0
	        : std::min(maximum_job_count, std::max(active_manifolds.size() / minimum_manifolds_per_job, size_t {1}));

	if (m_prepare_chunks.size() < job_count) {
		m_prepare_chunks.resize(job_count);
		m_prepare_chunk_rejected.resize(job_count);
	}

	std::vector<std::future<void>> futures;
	futures.reserve(job_count);

	{
		// Contacts are independent of each other so this only needs read access to bodies and the contact cache
		PhaseScope worker_phase {*this, SimulationPhase::mutation, SimulationPhase::worker_execution};

		for (size_t job_index = 0; job_index < job_count; ++job_index) {
			const size_t begin = job_index * active_manifolds.size() / job_count;
			const size_t end = (job_index + 1) * active_manifolds.size() / job_count;
			auto batch = std::span<const Manifold* const> {active_manifolds}.subspan(begin, end - begin);

			futures.emplace_back(toast::ThreadPool::push([this, batch, job_index] {
				ZoneScopedN("physics::PrepareConstraintsBatch");    // NOLINT
				std::vector<Constraint>& chunk = m_prepare_chunks[job_index];
				chunk.clear();
				size_t batch_contact_count = 0;
				for (const Manifold* manifold : batch) {
					batch_contact_count += std::min<size_t>(manifold->contact_count, manifold->contacts.size());
				}
				chunk.reserve(batch_contact_count);

				size_t rejected = 0;
				for (const Manifold* manifold : batch) {
					const size_t valid_contact_count = std::min<size_t>(manifold->contact_count, manifold->contacts.size());
					for (size_t contact_index = 0; contact_index < valid_contact_count; ++contact_index) {
						if (auto constraint = prepareConstraint(*manifold, manifold->contacts[contact_index])) {
							chunk.emplace_back(*constraint);
						} else {
							++rejected;
						}
					}
				}
				m_prepare_chunk_rejected[job_index] = rejected;
			}));
		}
	}

	// Gathered in dispatch order so this matches the order a serial pass would produce, buildIslands relies on it
	std::vector<Constraint>& constraints = m_constraints;
	constraints.clear();
	constraints.reserve(contact_count);
	size_t rejected_contact_count = 0;
	for (size_t job_index = 0; job_index < futures.size(); ++job_index) {
		futures[job_index].get();
		rejected_contact_count += m_prepare_chunk_rejected[job_index];
		constraints.insert(constraints.end(), m_prepare_chunks[job_index].begin(), m_prepare_chunks[job_index].end());
	}

	m_profile.constraints = constraints.size();
	m_profile.rejected_constraints = rejected_contact_count;
	m_profile.warm_started_constraints = std::ranges::count_if(constraints, [](const Constraint& constraint) {
		return constraint.accumulated_normal_impulse > 0.0f ||
		       glm::dot(constraint.accumulated_tangent_impulse, constraint.accumulated_tangent_impulse) != 0.0f;
	});

	ZoneValue(static_cast<uint64_t>(constraints.size()));
	return constraints;
}

auto Simulator::buildIslands(std::span<const Manifold> manifolds, const std::vector<Constraint>& constraints)
    -> std::vector<SimulationIsland>& {
	ZoneScopedN("physics::BuildIslands");

	m_island_parents.resize(m_bodies.size());
	m_island_participates.assign(m_bodies.size(), false);
	for (size_t index = 0; index < m_island_parents.size(); ++index) {
		m_island_parents[index] = index;
	}

	auto find_root = [this](size_t index) {
		while (m_island_parents[index] != index) {
			m_island_parents[index] = m_island_parents[m_island_parents[index]];
			index = m_island_parents[index];
		}
		return index;
	};

	const auto is_active_dynamic = [](const Body* body) {
		return body && body->type == BodyType::dynamic_body && body->enabled && body->awake;
	};

	size_t union_find_solved = 0;
	{
		ZoneScopedN("physics::IslandUnion");
		for (const Manifold& manifold : manifolds) {
			if (not shouldSolve(manifold)) {
				continue;
			}

			const Body* body_a = tryGetBody(manifold.pair.a.body);
			const Body* body_b = tryGetBody(manifold.pair.b.body);
			const bool a_is_dynamic = is_active_dynamic(body_a);
			const bool b_is_dynamic = is_active_dynamic(body_b);

			if (a_is_dynamic) {
				m_island_participates[manifold.pair.a.body.slot] = true;
			}
			if (b_is_dynamic) {
				m_island_participates[manifold.pair.b.body.slot] = true;
			}

			if (a_is_dynamic && b_is_dynamic) {
				const size_t root_a = find_root(manifold.pair.a.body.slot);
				const size_t root_b = find_root(manifold.pair.b.body.slot);
				if (root_a < root_b) {
					m_island_parents[root_b] = root_a;
				} else if (root_b < root_a) {
					m_island_parents[root_a] = root_b;
				}
			}
		}
	}
	(void)union_find_solved;
	// Force all objects in a joint in one island
	for (size_t joint_index = 0; joint_index < m_joints.size(); ++joint_index) {
		if (m_joint_active[joint_index] == 0) {
			continue;
		}

		const Joint& joint = m_joints[joint_index].joint;
		const BodyID id_a = joint.descriptor.body_a;
		const BodyID id_b = joint.descriptor.body_b;
		const bool a_is_dynamic = is_active_dynamic(tryGetBody(id_a));
		const bool b_is_dynamic = is_active_dynamic(tryGetBody(id_b));
		if (a_is_dynamic) {
			m_island_participates[id_a.slot] = true;
		}
		if (b_is_dynamic) {
			m_island_participates[id_b.slot] = true;
		}
		if (a_is_dynamic && b_is_dynamic) {
			const size_t root_a = find_root(id_a.slot);
			const size_t root_b = find_root(id_b.slot);
			if (root_a < root_b) {
				m_island_parents[root_b] = root_a;
			} else if (root_b < root_a) {
				m_island_parents[root_a] = root_b;
			}
		}
	}

	const size_t no_island = m_bodies.size();
	m_island_by_root.assign(m_bodies.size(), no_island);
	for (SimulationIsland& previous : m_islands) {
		previous.dynamic_bodies.clear();
		previous.constraints.clear();
		previous.manifold_indices.clear();
		previous.batch_offsets.clear();
		previous.joint_indices.clear();
		previous.joint_batch_offsets.clear();
		m_island_spares.emplace_back(std::move(previous));
	}
	m_islands.clear();
	std::vector<SimulationIsland>& islands = m_islands;

	for (size_t body_index = 0; body_index < m_bodies.size(); ++body_index) {
		if (not m_island_participates[body_index]) {
			continue;
		}

		const size_t root = find_root(body_index);
		if (m_island_by_root[root] == no_island) {
			const BodySlot& root_slot = m_bodies[root];
			m_island_by_root[root] = islands.size();
			SimulationIsland island;
			if (not m_island_spares.empty()) {
				island = std::move(m_island_spares.back());
				m_island_spares.pop_back();
			}
			island.sort_key = BodyID {.slot = static_cast<uint32_t>(root), .generation = root_slot.generation};
			islands.emplace_back(std::move(island));
		}

		const BodySlot& slot = m_bodies[body_index];
		islands[m_island_by_root[root]].dynamic_bodies.emplace_back(
		    BodyID {.slot = static_cast<uint32_t>(body_index), .generation = slot.generation}
		);
	}

	const auto island_for_pair = [&](const BroadPhasePair& pair) -> size_t {
		const Body* body_a = tryGetBody(pair.a.body);
		if (is_active_dynamic(body_a)) {
			return m_island_by_root[find_root(pair.a.body.slot)];
		}

		const Body* body_b = tryGetBody(pair.b.body);
		if (is_active_dynamic(body_b)) {
			return m_island_by_root[find_root(pair.b.body.slot)];
		}

		return no_island;
	};

	for (size_t manifold_index = 0; manifold_index < manifolds.size(); ++manifold_index) {
		if (not shouldSolve(manifolds[manifold_index])) {
			continue;
		}

		const size_t island_index = island_for_pair(manifolds[manifold_index].pair);
		if (island_index != no_island) {
			islands[island_index].manifold_indices.emplace_back(manifold_index);
		}
	}

	{
		ZoneScopedN("physics::IslandDistribute");
		ZoneValue(static_cast<uint64_t>(constraints.size()));
		for (const Constraint& constraint : constraints) {
			const size_t island_index = island_for_pair(constraint.pair);
			if (island_index != no_island) {
				islands[island_index].constraints.emplace_back(constraint);
			}
		}
	}

	for (size_t joint_index = 0; joint_index < m_joints.size(); ++joint_index) {
		if (m_joint_active[joint_index] == 0) {
			continue;
		}

		const Joint& joint = m_joints[joint_index].joint;
		const bool a_is_dynamic = is_active_dynamic(tryGetBody(joint.descriptor.body_a));
		const BodyID anchor_body = a_is_dynamic ? joint.descriptor.body_a : joint.descriptor.body_b;
		const size_t island_index = m_island_by_root[find_root(anchor_body.slot)];
		if (island_index != no_island) {
			islands[island_index].joint_indices.emplace_back(static_cast<uint32_t>(joint_index));
		}
	}

	// Shared across islands since none share a dynamic body so never reset between them, only once per call
	// A body holds a bit per colour it already uses, a body past every mask colour falls back to batches above it
	constexpr uint32_t k_mask_colors = 64;
	m_island_color_mask.assign(m_bodies.size(), 0);
	m_island_next_free_batch.assign(m_bodies.size(), k_mask_colors);

	{
		ZoneScopedN("physics::IslandColor");
		for (SimulationIsland& island : islands) {
			// Load bearing: makes the greedy coloring below deterministic, not just the final storage order
			// Body pair first so every shape pair between the same two bodies lands in one run
			// Honextly I thought this was going to help a lot but it barely does anything ngl
			std::ranges::sort(island.constraints, [](const Constraint& lhs, const Constraint& rhs) {
				if (lhs.body_a != rhs.body_a) {
					return lhs.body_a < rhs.body_a;
				}
				if (lhs.body_b != rhs.body_b) {
					return lhs.body_b < rhs.body_b;
				}
				if (lhs.pair != rhs.pair) {
					return lhs.pair < rhs.pair;
				}
				if (lhs.feature_a != rhs.feature_a) {
					return lhs.feature_a < rhs.feature_a;
				}
				return lhs.feature_b < rhs.feature_b;
			});

			m_island_constraint_batch.resize(island.constraints.size());
			uint32_t batch_count = island.constraints.empty() ? 0 : 1;
			size_t group_begin = 0;
			while (group_begin < island.constraints.size()) {
				const Constraint& constraint = island.constraints[group_begin];
				size_t group_end = group_begin + 1;
				while (group_end < island.constraints.size() && sameBodyPair(constraint, island.constraints[group_end])) {
					++group_end;
				}

				const Body* body_a = tryGetBody(constraint.body_a);
				const Body* body_b = tryGetBody(constraint.body_b);
				const bool a_dynamic = body_a != nullptr && movable(*body_a);
				const bool b_dynamic = body_b != nullptr && movable(*body_b);

				uint64_t used = 0;
				if (a_dynamic) {
					used |= m_island_color_mask[constraint.body_a.slot];
				}
				if (b_dynamic) {
					used |= m_island_color_mask[constraint.body_b.slot];
				}

				uint32_t batch = 0;
				if (used != ~uint64_t {0}) {
					batch = static_cast<uint32_t>(std::countr_one(used));
					const uint64_t bit = uint64_t {1} << batch;
					if (a_dynamic) {
						m_island_color_mask[constraint.body_a.slot] |= bit;
					}
					if (b_dynamic) {
						m_island_color_mask[constraint.body_b.slot] |= bit;
					}
				} else {
					batch = k_mask_colors;
					if (a_dynamic) {
						batch = std::max(batch, m_island_next_free_batch[constraint.body_a.slot]);
					}
					if (b_dynamic) {
						batch = std::max(batch, m_island_next_free_batch[constraint.body_b.slot]);
					}
					if (a_dynamic) {
						m_island_next_free_batch[constraint.body_a.slot] = batch + 1;
					}
					if (b_dynamic) {
						m_island_next_free_batch[constraint.body_b.slot] = batch + 1;
					}
				}

				std::fill(
				    m_island_constraint_batch.begin() + static_cast<std::ptrdiff_t>(group_begin),
				    m_island_constraint_batch.begin() + static_cast<std::ptrdiff_t>(group_end),
				    batch
				);
				batch_count = std::max(batch_count, batch + 1);
				group_begin = group_end;
			}

			// Counting sort into batch contiguous storage stable within a batch since i is scanned in order
			island.batch_offsets.assign(batch_count + 1, 0);
			for (uint32_t batch : m_island_constraint_batch) {
				++island.batch_offsets[batch + 1];
			}
			for (size_t i = 1; i < island.batch_offsets.size(); ++i) {
				island.batch_offsets[i] += island.batch_offsets[i - 1];
			}
			// Reused scratch grows to the largest island seen instead of a fresh allocation every island every tick
			m_island_reordered_scratch.resize(island.constraints.size());
			m_island_batch_cursor.assign(island.batch_offsets.begin(), island.batch_offsets.end() - 1);
			for (size_t i = 0; i < island.constraints.size(); ++i) {
				m_island_reordered_scratch[m_island_batch_cursor[m_island_constraint_batch[i]]++] = island.constraints[i];
			}
			island.constraints.swap(m_island_reordered_scratch);
		}
	}

	// one joint at a time
	m_joint_next_free_batch.assign(m_bodies.size(), 0);
	for (SimulationIsland& island : islands) {
		if (island.joint_indices.empty()) {
			continue;
		}

		std::ranges::sort(island.joint_indices);
		std::vector<uint32_t> batch_of(island.joint_indices.size(), 0);
		uint32_t batch_count = 1;
		for (size_t position = 0; position < island.joint_indices.size(); ++position) {
			const Joint& joint = m_joints[island.joint_indices[position]].joint;
			const Body* body_a = tryGetBody(joint.descriptor.body_a);
			const Body* body_b = tryGetBody(joint.descriptor.body_b);
			const bool a_moves = body_a != nullptr && movable(*body_a);
			const bool b_moves = body_b != nullptr && movable(*body_b);

			uint32_t batch = 0;
			if (a_moves) {
				batch = std::max(batch, m_joint_next_free_batch[joint.descriptor.body_a.slot]);
			}
			if (b_moves) {
				batch = std::max(batch, m_joint_next_free_batch[joint.descriptor.body_b.slot]);
			}
			batch_of[position] = batch;
			batch_count = std::max(batch_count, batch + 1);
			if (a_moves) {
				m_joint_next_free_batch[joint.descriptor.body_a.slot] = batch + 1;
			}
			if (b_moves) {
				m_joint_next_free_batch[joint.descriptor.body_b.slot] = batch + 1;
			}
		}

		island.joint_batch_offsets.assign(batch_count + 1, 0);
		for (const uint32_t batch : batch_of) {
			++island.joint_batch_offsets[batch + 1];
		}
		for (size_t i = 1; i < island.joint_batch_offsets.size(); ++i) {
			island.joint_batch_offsets[i] += island.joint_batch_offsets[i - 1];
		}
		std::vector<uint32_t> reordered(island.joint_indices.size());
		std::vector<size_t> cursor(island.joint_batch_offsets.begin(), island.joint_batch_offsets.end() - 1);
		for (size_t position = 0; position < island.joint_indices.size(); ++position) {
			reordered[cursor[batch_of[position]]++] = island.joint_indices[position];
		}
		island.joint_indices.swap(reordered);
	}

	std::ranges::sort(islands, [](const SimulationIsland& lhs, const SimulationIsland& rhs) {
		return lhs.sort_key < rhs.sort_key;
	});

	ZoneValue(static_cast<uint64_t>(islands.size()));
	return islands;
}

auto Simulator::prepareConstraint(const Manifold& manifold, const ContactPoint& contact) const -> std::optional<Constraint> {
	const Body* body_a = tryGetBody(manifold.pair.a.body);
	const Body* body_b = tryGetBody(manifold.pair.b.body);
	if (not body_a || not body_b) {
		return std::nullopt;
	}

	const bool normal_is_finite =
	    std::isfinite(manifold.normal.x) && std::isfinite(manifold.normal.y) && std::isfinite(manifold.normal.z);
	const bool contact_is_finite =
	    std::isfinite(contact.position.x) && std::isfinite(contact.position.y) && std::isfinite(contact.position.z);
	if (not normal_is_finite || not contact_is_finite || not std::isfinite(contact.penetration) || contact.penetration < 0.0f) {
		return std::nullopt;
	}

	const glm::vec3 r_a = contact.position - body_a->worldCenterOfMass();
	const glm::vec3 r_b = contact.position - body_b->worldCenterOfMass();
	const auto normal_mass = effectiveMassAlong(*body_a, *body_b, r_a, r_b, manifold.normal);
	if (not normal_mass) {
		return std::nullopt;
	}
	const glm::vec3 relative_velocity = velocityAtPoint(*body_b, r_b) - velocityAtPoint(*body_a, r_a);
	const float initial_normal_speed = glm::dot(relative_velocity, manifold.normal);
	const CachedContact* cached_contact =
	    findCachedContact(manifold.pair, manifold.normal_index, contact.feature_a, contact.feature_b);
	const float restitution = contact.material.restitution;
	const float bounce_threshold = tunables().bounce_threshold;
	float restitution_bias = 0.0f;
	if (initial_normal_speed < -bounce_threshold) {
		restitution_bias = -restitution * initial_normal_speed;
	}

	const glm::vec3 tangent_velocity = relative_velocity - manifold.normal * initial_normal_speed;
	const float tangent_length_sq = glm::dot(tangent_velocity, tangent_velocity);
	// a body resting without any slip still gets grip aligned with the slip
	const glm::vec3 tangent_1 =
	    tangent_length_sq > 1.0e-10f ? tangent_velocity / std::sqrt(tangent_length_sq) : _detail::perpendicularTo(manifold.normal);
	const glm::vec3 tangent_2 = glm::cross(manifold.normal, tangent_1);
	const float tangent_mass_1 = effectiveMassAlong(*body_a, *body_b, r_a, r_b, tangent_1).value_or(0.0f);
	const float tangent_mass_2 = effectiveMassAlong(*body_a, *body_b, r_a, r_b, tangent_2).value_or(0.0f);

	// kinetic friction cannot be higher than static
	const float static_friction = contact.material.static_friction;
	const float dynamic_friction = std::min(contact.material.dynamic_friction, static_friction);

	// the comparison is false for NaN so a bad material counts as none, and most contacts skip the masses entirely
	const float rolling_friction = contact.material.rolling_friction > 0.0f ? contact.material.rolling_friction : 0.0f;
	const float spin_friction = contact.material.spin_friction > 0.0f ? contact.material.spin_friction : 0.0f;
	float rolling_mass_1 = 0.0f;
	float rolling_mass_2 = 0.0f;
	float spin_mass = 0.0f;
	if (rolling_friction > 0.0f) {
		rolling_mass_1 = angularMassAround(*body_a, *body_b, tangent_1);
		rolling_mass_2 = angularMassAround(*body_a, *body_b, tangent_2);
	}
	if (spin_friction > 0.0f) {
		spin_mass = angularMassAround(*body_a, *body_b, manifold.normal);
	}

	float accumulated_normal_impulse = 0.0f;
	glm::vec2 accumulated_tangent_impulse = {};
	if (cached_contact && std::isfinite(cached_contact->normal_impulse)) {
		accumulated_normal_impulse = std::max(cached_contact->normal_impulse, 0.0f);
		const bool tangent_impulse_is_finite = std::isfinite(cached_contact->tangent_impulse.x) &&
		                                       std::isfinite(cached_contact->tangent_impulse.y) &&
		                                       std::isfinite(cached_contact->tangent_impulse.z);
		if (tangent_impulse_is_finite) {
			accumulated_tangent_impulse = {
			  glm::dot(cached_contact->tangent_impulse, tangent_1), glm::dot(cached_contact->tangent_impulse, tangent_2)
			};
			const float static_limit = static_friction * accumulated_normal_impulse;
			const float length = glm::length(accumulated_tangent_impulse);
			if (length > static_limit) {
				accumulated_tangent_impulse *= static_limit / length;
			}
		}
	}

	return Constraint {
	  .pair = manifold.pair,
	  .normal_index = manifold.normal_index,
	  .feature_a = contact.feature_a,
	  .feature_b = contact.feature_b,
	  .body_a = manifold.pair.a.body,
	  .body_b = manifold.pair.b.body,
	  .contact_point = contact.position,
	  .normal = manifold.normal,
	  .tangent_1 = tangent_1,
	  .tangent_2 = tangent_2,
	  .r_a = r_a,
	  .r_b = r_b,
	  .penetration = contact.penetration,
	  .normal_mass = normal_mass.value_or(0.0f),
	  .tangent_mass_1 = tangent_mass_1,
	  .tangent_mass_2 = tangent_mass_2,
	  .restitution_bias = restitution_bias,
	  .static_friction = static_friction,
	  .dynamic_friction = dynamic_friction,
	  .accumulated_normal_impulse = accumulated_normal_impulse,
	  .accumulated_tangent_impulse = accumulated_tangent_impulse,
	  .rolling_friction = rolling_friction,
	  .spin_friction = spin_friction,
	  .rolling_mass_1 = rolling_mass_1,
	  .rolling_mass_2 = rolling_mass_2,
	  .spin_mass = spin_mass,
	};
}

void Simulator::warmStartConstraints(std::span<Constraint> constraints) {
	ZoneScopedN("physics::WarmStartConstraints");

	for (Constraint& constraint : constraints) {
		Body* body_a = tryGetBody(constraint.body_a);
		Body* body_b = tryGetBody(constraint.body_b);
		if (not body_a || not body_b) {
			continue;
		}

		const glm::vec3 impulse = constraint.normal * constraint.accumulated_normal_impulse +
		                          constraint.tangent_1 * constraint.accumulated_tangent_impulse.x +
		                          constraint.tangent_2 * constraint.accumulated_tangent_impulse.y;
		const bool impulse_is_finite = std::isfinite(impulse.x) && std::isfinite(impulse.y) && std::isfinite(impulse.z);
		if (impulse_is_finite) {
			applyImpulse(*body_a, *body_b, constraint.r_a, constraint.r_b, impulse);
		}
	}
}

void Simulator::storeConstraintImpulses(std::span<const Constraint> constraints) {
	ZoneScopedN("physics::StoreConstraintImpulses");

	for (const Constraint& constraint : constraints) {
		CachedContact* cached =
		    findCachedContact(constraint.pair, constraint.normal_index, constraint.feature_a, constraint.feature_b);
		if (not cached) {
			continue;
		}

		cached->normal_impulse = constraint.accumulated_normal_impulse;
		cached->tangent_impulse = constraint.tangent_1 * constraint.accumulated_tangent_impulse.x +
		                          constraint.tangent_2 * constraint.accumulated_tangent_impulse.y;
	}
}

auto Simulator::solveConstraintBatch(std::span<Constraint> batch) -> size_t {
	size_t invalid_count = 0;
	for (Constraint& constraint : batch) {
		if (not solveConstraint(constraint)) {
			++invalid_count;
		}
	}
	return invalid_count;
}

void Simulator::solveIslands(std::vector<SimulationIsland>& islands) {
	ZoneScopedN("physics::SolveIslands");
	ZoneValue(static_cast<uint64_t>(islands.size()));

	m_joint_substepped.assign(m_bodies.size(), 0);
	if (islands.empty()) {
		return;
	}
#if defined(TOAST_DEV_TOOLS)
	const bool time_jointed = tunables().debug_window;
	if (time_jointed) {
		m_debug_island_ms.assign(islands.size(), 0.0f);
	}
#endif
	PhaseScope worker_phase {*this, SimulationPhase::mutation, SimulationPhase::worker_execution};

	const size_t worker_count = std::max(toast::ThreadPool::workerCount(), static_cast<size_t>(1));

	// Warm start is one pass over each island constraints cheap enough to just do right here
	for (SimulationIsland& island : islands) {
		warmStartConstraints(island.constraints);
	}

	// Solve in lockstep waves a wave can be chunked across islands since none share a dynamic body
	const uint32_t solver_iterations = tunables().solver_iterations;
	size_t max_batches = 0;
	for (const SimulationIsland& island : islands) {
		max_batches = std::max(max_batches, island.batch_offsets.empty() ? size_t {0} : island.batch_offsets.size() - 1);
	}
	m_profile.max_constraint_batches = max_batches;

	std::vector<size_t> plain_islands;
	std::vector<size_t> jointed_islands;
	for (size_t island_index = 0; island_index < islands.size(); ++island_index) {
		(islands[island_index].joint_indices.empty() ? plain_islands : jointed_islands).push_back(island_index);
	}

	size_t invalid_constraint_count = 0;
	std::vector<std::span<Constraint>> wave_spans;
	std::vector<size_t> active_islands;
	const auto solve_contact_waves = [&](std::span<const size_t> island_set) {
		active_islands.clear();
		for (const size_t island_index : island_set) {
			if (islands[island_index].batch_offsets.size() > 1) {
				active_islands.push_back(island_index);
			}
		}

		for (size_t wave = 0; wave < max_batches && not active_islands.empty(); ++wave) {
			wave_spans.clear();
			for (const size_t island_index : active_islands) {
				SimulationIsland& island = islands[island_index];
				const size_t begin = island.batch_offsets[wave];
				const size_t end = island.batch_offsets[wave + 1];
				if (end > begin) {
					wave_spans.push_back(std::span<Constraint> {island.constraints}.subspan(begin, end - begin));
				}
			}
			std::erase_if(active_islands, [&](size_t island_index) { return wave + 2 >= islands[island_index].batch_offsets.size(); });
			if (wave_spans.empty()) {
				continue;
			}

			size_t wave_total = 0;
			for (const std::span<Constraint>& span : wave_spans) {
				wave_total += span.size();
			}
			if (wave_total < tunables().min_wave_constraints_for_dispatch) {
				// Not enough work this wave to be worth a thread pool round trip
				for (const std::span<Constraint>& span : wave_spans) {
					invalid_constraint_count += solveConstraintBatch(span);
				}
				continue;
			}

			auto chunks = chunkConstraintWave(wave_spans, worker_count);
			if (chunks.size() <= 1) {
				for (const std::span<Constraint>& span : wave_spans) {
					invalid_constraint_count += solveConstraintBatch(span);
				}
				continue;
			}

			// pushRaw + one shared counter instead of one std::future per chunk, cheaper at this call volume
			m_wave_chunk_invalid_counts.assign(chunks.size(), 0);
			std::atomic<size_t> chunks_remaining {chunks.size()};
			for (size_t chunk_index = 0; chunk_index < chunks.size(); ++chunk_index) {
				toast::ThreadPool::pushRaw([this, pieces = std::move(chunks[chunk_index].pieces), chunk_index, &chunks_remaining] {
					ZoneScopedN("physics::ConstraintWaveChunk");    // NOLINT
					size_t invalid = 0;
					for (const std::span<Constraint>& piece : pieces) {
						invalid += solveConstraintBatch(piece);
					}
					m_wave_chunk_invalid_counts[chunk_index] = invalid;
					chunks_remaining.fetch_sub(1, std::memory_order_acq_rel);
				});
			}
			while (chunks_remaining.load(std::memory_order_acquire) != 0) {
				std::this_thread::yield();
			}
			for (size_t invalid : m_wave_chunk_invalid_counts) {
				invalid_constraint_count += invalid;
			}
		}
	};

	for (uint32_t iteration = 0; iteration < solver_iterations; ++iteration) {
		ZoneScopedN("iteration");
		ZoneValue(static_cast<uint64_t>(iteration));
		solve_contact_waves(plain_islands);
	}

	if (not jointed_islands.empty()) {
		ZoneScopedN("physics::JointSubsteps");
		ZoneValue(static_cast<uint64_t>(jointed_islands.size()));
		const uint32_t substeps = std::max(tunables().joint_substeps, 1u);
		const float substep_dt = static_cast<float>(Accumulator::fixedDelta()) / static_cast<float>(substeps);
		const uint32_t substep_iterations = std::max((solver_iterations + substeps - 1) / substeps, 1u);
		const uint32_t position_iterations = tunables().position_iterations;

		if (m_position_shift.size() < m_bodies.size()) {
			m_position_shift.resize(m_bodies.size(), glm::vec3(0.0f));
		}
		if (m_joint_predicted_center.size() < m_bodies.size()) {
			m_joint_predicted_center.resize(m_bodies.size(), glm::vec3(0.0f));
		}

		m_jointed_invalid_counts.assign(jointed_islands.size(), 0);
		const auto solve_island = [&](size_t jointed_index) {
			ZoneScopedN("physics::JointedIsland");    // NOLINT
			SimulationIsland& island = islands[jointed_islands[jointed_index]];
			ZoneValue(static_cast<uint64_t>(island.joint_indices.size()));
#if defined(TOAST_DEV_TOOLS)
			const auto island_start = std::chrono::steady_clock::now();
#endif
			solveJointedIsland(
			    island, substeps, substep_dt, substep_iterations, position_iterations, m_jointed_invalid_counts[jointed_index]
			);
#if defined(TOAST_DEV_TOOLS)
			// One job per island index, so no two writers share a slot
			if (time_jointed) {
				m_debug_island_ms[jointed_islands[jointed_index]] =
				    std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - island_start).count();
			}
#endif
		};

		size_t total_joints = 0;
		for (const size_t island_index : jointed_islands) {
			total_joints += islands[island_index].joint_indices.size();
		}
		const size_t job_count = std::min(worker_count, jointed_islands.size());
		if (job_count <= 1 || total_joints < tunables().min_wave_joints_for_dispatch) {
			for (size_t jointed_index = 0; jointed_index < jointed_islands.size(); ++jointed_index) {
				solve_island(jointed_index);
			}
		} else {
			m_jointed_order.resize(jointed_islands.size());
			std::iota(m_jointed_order.begin(), m_jointed_order.end(), size_t {0});
			const auto cost = [&](size_t jointed_index) {
				const SimulationIsland& island = islands[jointed_islands[jointed_index]];
				return island.joint_indices.size() + island.constraints.size();
			};
			std::ranges::sort(m_jointed_order, [&](size_t lhs, size_t rhs) { return cost(lhs) > cost(rhs); });
			m_jointed_jobs.resize(job_count);
			std::vector<size_t> load(job_count, 0);
			for (std::vector<size_t>& job : m_jointed_jobs) {
				job.clear();
			}
			for (const size_t jointed_index : m_jointed_order) {
				const size_t lightest = static_cast<size_t>(std::ranges::min_element(load) - load.begin());
				m_jointed_jobs[lightest].push_back(jointed_index);
				load[lightest] += cost(jointed_index);
			}

			std::atomic<size_t> jobs_remaining {job_count - 1};
			for (size_t job = 1; job < job_count; ++job) {
				toast::ThreadPool::pushRaw([&solve_island, &jobs_remaining, &work = m_jointed_jobs[job]] {
					for (const size_t jointed_index : work) {
						solve_island(jointed_index);
					}
					jobs_remaining.fetch_sub(1, std::memory_order_acq_rel);
				});
			}
			// The simulator thread takes a share instead of only waiting
			for (const size_t jointed_index : m_jointed_jobs[0]) {
				solve_island(jointed_index);
			}
			{
				ZoneScopedNC("physics::JointedIslandAwait", 0x202020);
				while (jobs_remaining.load(std::memory_order_acquire) != 0) {
					std::this_thread::yield();
				}
			}
		}
		for (const size_t invalid : m_jointed_invalid_counts) {
			invalid_constraint_count += invalid;
		}
	}

	m_profile.invalid_constraints = invalid_constraint_count;

	// Position correction is one pass over each island manifolds same reasoning as warm start above
	size_t position_correction_count = 0;
	for (SimulationIsland& island : islands) {
		position_correction_count += correctPositions(island.manifold_indices);
	}
	if (not jointed_islands.empty()) {
		for (const size_t island_index : jointed_islands) {
			for (const BodyID id : islands[island_index].dynamic_bodies) {
				m_position_shift[id.slot] = glm::vec3(0.0f);
			}
		}
	}
	m_profile.position_corrections = position_correction_count;

	m_profile.island_jobs = islands.size();

	for (const SimulationIsland& island : islands) {
		storeConstraintImpulses(island.constraints);
	}
}

void Simulator::solveJointedIsland(
    SimulationIsland& island, uint32_t substeps, float substep_dt, uint32_t substep_iterations, uint32_t position_iterations,
    size_t& invalid_constraint_count
) {
	const auto settle_inertia = [](Body& body) {
		const glm::mat3 rotation = glm::mat3_cast(body.rotation);
		body.inverse_inertia_world = rotation * body.inverse_inertia_local * glm::transpose(rotation);
	};
	const auto advance = [&settle_inertia, substep_dt](Body& body) {
		for (int axis = 0; axis < 3; ++axis) {
			if (body.lock_position[axis]) {
				body.linear_velocity[axis] = 0.0f;
			}
			if (body.lock_rotation[axis]) {
				body.angular_velocity[axis] = 0.0f;
			}
		}
		const glm::vec3 center = body.worldCenterOfMass() + (body.linear_velocity * substep_dt);
		const glm::quat spin {0.0f, body.angular_velocity.x, body.angular_velocity.y, body.angular_velocity.z};
		const glm::quat next = body.rotation + ((0.5f * substep_dt) * (spin * body.rotation));
		const float length_squared = glm::dot(next, next);
		if (std::isfinite(length_squared) && length_squared > 1.0e-10f) {
			body.rotation = glm::normalize(next);
		}
		body.position = center - (body.rotation * body.local_center_of_mass);
		settle_inertia(body);
	};
	const auto for_each_body = [&](const auto& per_body) {
		for (const BodyID id : island.dynamic_bodies) {
			if (Body* body = tryGetBody(id); body != nullptr) {
				per_body(id, *body);
			}
		}
	};
	const auto for_each_joint = [&](const auto& per_joint) {
		for (const uint32_t joint_index : island.joint_indices) {
			JointSlot& slot = m_joints[joint_index];
			Body* body_a = nullptr;
			Body* body_b = nullptr;
			jointBodies(slot.joint, body_a, body_b);
			per_joint(joint_index, slot.joint, *body_a, *body_b);
		}
	};
	const auto measure_shift = [&] {
		for_each_body([&](BodyID id, Body& body) {
			m_position_shift[id.slot] = body.worldCenterOfMass() - m_joint_predicted_center[id.slot];
		});
	};
	const auto open_contacts = [&](bool first) {
		for (Constraint& constraint : island.constraints) {
			const float separation =
			    -constraint.penetration +
			    glm::dot(m_position_shift[constraint.body_b.slot] - m_position_shift[constraint.body_a.slot], constraint.normal);
			const float closing = std::max(separation, 0.0f) / substep_dt;
			constraint.closing_speed = first ? closing : std::min(constraint.closing_speed, closing);
		}
	};

	for_each_body([&](BodyID id, Body& body) {
		m_joint_predicted_center[id.slot] = body.worldCenterOfMass();
		m_joint_substepped[id.slot] = 1;
		body.position = body.previous_position;
		body.rotation = body.previous_rotation;
		settle_inertia(body);
	});
	measure_shift();

	for (uint32_t substep = 0; substep < substeps; ++substep) {
		for_each_joint([&](uint32_t joint_index, Joint& joint, Body& body_a, Body& body_b) {
			_detail::JointRow& row = m_joint_rows[joint_index];
			const _detail::JointRow previous = row;
			row = _detail::prepareJoint(joint, body_a, body_b, substep_dt);
			if (substep == 0) {
				_detail::warmStartJoint(row, joint, body_a, body_b);
			} else {
				row.bounce_lower = std::min(row.bounce_lower, previous.bounce_lower);
				row.bounce_upper = std::min(row.bounce_upper, previous.bounce_upper);
			}
		});

		open_contacts(substep == 0);
		for (uint32_t iteration = 0; iteration < substep_iterations; ++iteration) {
			for_each_joint([&](uint32_t joint_index, Joint& joint, Body& body_a, Body& body_b) {
				_detail::solveJoint(m_joint_rows[joint_index], joint, body_a, body_b);
			});
			invalid_constraint_count += solveConstraintBatch(island.constraints);
		}

		for_each_body([&](BodyID, Body& body) { advance(body); });

		const uint32_t passes = substep + 1 == substeps ? position_iterations : 1u;
		for (uint32_t pass = 0; pass < passes; ++pass) {
			for_each_joint([](uint32_t, Joint& joint, Body& body_a, Body& body_b) {
				_detail::correctJointPositions(joint, body_a, body_b);
			});
		}
		measure_shift();
	}

	for (Constraint& constraint : island.constraints) {
		constraint.closing_speed = 0.0f;
	}
}

auto Simulator::solveConstraint(Constraint& constraint) -> bool {
	Body* body_a = tryGetBody(constraint.body_a);
	Body* body_b = tryGetBody(constraint.body_b);

	if (!body_a || !body_b) {
		return false;
	}

	if (!solveNormal(constraint, *body_a, *body_b)) {
		return false;
	}

	if (!solveFriction(constraint, *body_a, *body_b)) {
		return false;
	}

	// most materials leave both at zero and skip this
	if (constraint.rolling_friction > 0.0f || constraint.spin_friction > 0.0f) {
		return solveRolling(constraint, *body_a, *body_b);
	}
	return true;
}

void Simulator::addForce(BodyID body, glm::vec3 force, glm::vec3 offset) {
	if (not onSimulatorThread()) {
		request([body, force, offset] { addForce(body, force, offset); });
		return;
	}
	runPendingRequests();

	if (not instance || not instance->mainThreadMutationAllowed()) {
		return;
	}

	Body* b = instance->tryGetBody(body);
	if (b == nullptr || not b->enabled || b->type != BodyType::dynamic_body || b->inverse_mass <= 0.0f) {
		return;
	}
	if (not std::isfinite(glm::dot(force, force)) || not std::isfinite(glm::dot(offset, offset))) {
		return;
	}

	if (b->sleep_locked) {
		instance->unlockSleep(body);
	}
	wakeBody(body);

	const glm::vec3 impulse = force * static_cast<float>(Accumulator::fixedDelta());
	b->linear_velocity += impulse * b->inverse_mass;
	b->angular_velocity += b->inverse_inertia_world * glm::cross(offset, impulse);
}

}

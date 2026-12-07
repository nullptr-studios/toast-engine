#include "debug_visuals.hpp"

#include "physics_settings.hpp"
#include "simulator.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <limits>
#include <toast/renderer/debug/debug_draw.hpp>
#include <toast/renderer/vulkan_renderer.hpp>
#include <tracy/Tracy.hpp>

namespace physics {
namespace {

const glm::vec4 k_fixed {0.55F, 0.57F, 0.62F, 0.9F};
const glm::vec4 k_kinematic {1.0F, 0.85F, 0.2F, 0.95F};
const glm::vec4 k_awake {0.2F, 1.0F, 0.4F, 0.95F};
const glm::vec4 k_asleep {0.3F, 0.55F, 1.0F, 0.95F};
const glm::vec4 k_contact {1.0F, 0.3F, 0.3F, 1.0F};
const glm::vec4 k_bounds {0.9F, 0.9F, 0.9F, 0.35F};
const glm::vec4 k_velocity {0.3F, 0.9F, 1.0F, 1.0F};
const glm::vec4 k_center {1.0F, 0.6F, 0.1F, 1.0F};

#if defined(TOAST_DEV_TOOLS)
const glm::vec4 k_selected {1.0F, 1.0F, 1.0F, 1.0F};
const glm::vec4 k_impulse {1.0F, 0.45F, 0.9F, 1.0F};

#endif

}

#if defined(TOAST_DEV_TOOLS)
/// Golden ratio hue walk so neighbouring indices get far apart colors
auto debugIslandColor(uint32_t index) -> glm::vec4 {
	const float hue = glm::fract(static_cast<float>(index) * 0.618034F) * 6.0F;
	const float saturation = 0.75F;
	const float chroma = saturation;
	const float x = chroma * (1.0F - std::abs(std::fmod(hue, 2.0F) - 1.0F));
	glm::vec3 rgb {};
	switch (static_cast<int>(hue)) {
		case 0: rgb = {chroma, x, 0.0F}; break;
		case 1: rgb = {x, chroma, 0.0F}; break;
		case 2: rgb = {0.0F, chroma, x}; break;
		case 3: rgb = {0.0F, x, chroma}; break;
		case 4: rgb = {x, 0.0F, chroma}; break;
		default: rgb = {chroma, 0.0F, x}; break;
	}
	return {rgb + glm::vec3(1.0F - chroma), 0.95F};
}

auto debugLegend() -> std::span<const DebugLegendEntry> {
	static const std::array<DebugLegendEntry, 10> k_legend {
	  {
	   {.name = "Awake", .meaning = "Dynamic body that is simulating", .color = k_awake},
	   {.name = "Asleep", .meaning = "Dynamic body that is skipped until something wakes it", .color = k_asleep},
	   {.name = "Kinematic", .meaning = "Moved by code, pushes others, nothing pushes it", .color = k_kinematic},
	   {.name = "Static", .meaning = "Never moves. Faded shapes are disabled", .color = k_fixed},
	   {.name = "Bounds", .meaning = "Box the broad phase tests first", .color = k_bounds},
	   {.name = "Contact", .meaning = "Contact point and normal, bigger sphere means deeper overlap", .color = k_contact},
	   {.name = "Impulse", .meaning = "Push the solver applied at a contact, longer is harder", .color = k_impulse},
	   {.name = "Velocity", .meaning = "Where an awake body is heading", .color = k_velocity},
	   {.name = "Center of mass", .meaning = "Where gravity and pushes act", .color = k_center},
	   {.name = "Selected", .meaning = "The island or body picked in the window, the rest is dimmed", .color = k_selected},
	   }
	};
	return k_legend;
}

void Simulator::fillBodyIslands(std::span<const SimulationIsland> islands, std::vector<uint32_t>& out) const {
	out.assign(m_bodies.size(), k_debug_no_island);
	for (size_t i = 0; i < islands.size(); ++i) {
		for (const BodyID body : islands[i].dynamic_bodies) {
			if (body.slot < out.size()) {
				out[body.slot] = static_cast<uint32_t>(i);
			}
		}
	}
}

void Simulator::captureDebugSnapshot(std::span<const SimulationIsland> islands) {
	ZoneScopedN("physics::CaptureDebugSnapshot");
	PhysicsDebugSnapshot& snap = m_debug_scratch;
	snap.tick_index = m_tick_index;

	// History
	DebugTickSample sample;
	const auto phase = [&sample](DebugPhase p, double ms) { sample.phase_ms[static_cast<size_t>(p)] = static_cast<float>(ms); };
	phase(DebugPhase::damage, m_profile.damage_apply_ms);
	phase(DebugPhase::connectivity, m_profile.connectivity_ms);
	phase(DebugPhase::narrow, m_profile.narrow_phase_ms);
	phase(DebugPhase::cache, m_profile.cache_update_ms);
	phase(DebugPhase::wake, m_profile.wake_groups_ms);
	phase(DebugPhase::prepare, m_profile.prepare_constraints_ms);
	phase(DebugPhase::build_islands, m_profile.build_islands_ms);
	phase(DebugPhase::solve, m_profile.island_solve_ms);
	phase(DebugPhase::sleep, m_profile.sleep_update_ms);
	float accounted = 0.0f;
	for (const float ms : sample.phase_ms) {
		accounted += ms;
	}
	phase(DebugPhase::other, std::max(0.0, m_profile.tick_ms - static_cast<double>(accounted)));
	sample.tick_ms = static_cast<float>(m_profile.tick_ms);
	sample.dynamic_bodies = static_cast<uint32_t>(m_profile.dynamic_body_count);
	sample.awake_bodies = static_cast<uint32_t>(m_profile.awake_body_count);
	sample.bodies_slept = static_cast<uint32_t>(m_profile.bodies_slept);
	sample.manifolds = static_cast<uint32_t>(m_profile.manifold_count);
	sample.constraints = static_cast<uint32_t>(m_profile.constraints);
	sample.islands = static_cast<uint32_t>(islands.size());
	sample.max_batches = static_cast<uint32_t>(m_profile.max_constraint_batches);
	sample.woken_approach = static_cast<uint32_t>(m_profile.woken_by_approach);
	sample.woken_racing = static_cast<uint32_t>(m_profile.woken_by_racing);
	sample.woken_contact_end = static_cast<uint32_t>(m_profile.woken_by_contact_end);
	sample.woken_support_loss = static_cast<uint32_t>(m_profile.woken_by_support_loss);
	sample.contact_begins = static_cast<uint32_t>(m_profile.contact_begins);
	sample.contact_ends = static_cast<uint32_t>(m_profile.contact_ends);
	if (m_debug_history.size() < k_debug_history) {
		m_debug_history.push_back(sample);
	} else {
		m_debug_history[m_debug_history_head] = sample;
		m_debug_history_head = (m_debug_history_head + 1) % k_debug_history;
	}
	snap.history.clear();
	snap.history.insert(
	    snap.history.end(), m_debug_history.begin() + static_cast<ptrdiff_t>(m_debug_history_head), m_debug_history.end()
	);
	snap.history.insert(
	    snap.history.end(), m_debug_history.begin(), m_debug_history.begin() + static_cast<ptrdiff_t>(m_debug_history_head)
	);

	// Islands
	const bool timed = m_debug_island_ms.size() == islands.size();
	const std::optional<BodyID> selected = debugSelectedIsland();
	bool selected_found = false;
	snap.islands.clear();
	snap.islands.reserve(islands.size());
	for (size_t i = 0; i < islands.size(); ++i) {
		const SimulationIsland& island = islands[i];
		DebugIslandRow row;
		row.sort_key = island.sort_key;
		row.bodies = static_cast<uint32_t>(island.dynamic_bodies.size());
		row.constraints = static_cast<uint32_t>(island.constraints.size());
		row.manifolds = static_cast<uint32_t>(island.manifold_indices.size());
		row.joints = static_cast<uint32_t>(island.joint_indices.size());
		row.batches = island.batch_offsets.size() < 2 ? 0 : static_cast<uint32_t>(island.batch_offsets.size() - 1);
		for (size_t b = 0; b + 1 < island.batch_offsets.size(); ++b) {
			row.widest_batch = std::max(row.widest_batch, static_cast<uint32_t>(island.batch_offsets[b + 1] - island.batch_offsets[b]));
		}
		for (const Constraint& constraint : island.constraints) {
			row.max_penetration = std::max(row.max_penetration, constraint.penetration);
			row.normal_impulse += constraint.accumulated_normal_impulse;
		}
		row.jointed = !island.joint_indices.empty();
		row.jointed_ms = timed ? m_debug_island_ms[i] : 0.0f;
		row.sets_wave_count = !row.jointed && row.batches > 0 && row.batches == m_profile.max_constraint_batches;
		selected_found = selected_found || (selected && island.sort_key == *selected);
		snap.islands.push_back(row);
	}
	if (selected && !selected_found) {
		setDebugSelectedIsland(std::nullopt);
	}

	static thread_local std::vector<uint32_t> body_island;
	fillBodyIslands(islands, body_island);
	for (const ShapeSlot& slot : m_shapes) {
		if (!slot.occupied || !slot.shape.enabled) {
			continue;
		}
		const BodyID owner = slot.shape.owner;
		if (owner.slot >= body_island.size() || body_island[owner.slot] == k_debug_no_island || !m_bodies[owner.slot].occupied) {
			continue;
		}
		AABB& bounds = snap.islands[body_island[owner.slot]].bounds;
		const AABB shape_bounds = worldShapeBounds(m_bodies[owner.slot].body, slot.shape);
		bounds.min = glm::min(bounds.min, shape_bounds.min);
		bounds.max = glm::max(bounds.max, shape_bounds.max);
	}

	// Manifolds, impulses summed per pair over the solved constraints
	static thread_local std::vector<std::pair<BroadPhasePair, float>> pair_impulse;
	pair_impulse.clear();
	for (const SimulationIsland& island : islands) {
		for (const Constraint& constraint : island.constraints) {
			pair_impulse.emplace_back(constraint.pair, constraint.accumulated_normal_impulse);
		}
	}
	std::ranges::sort(pair_impulse, {}, &std::pair<BroadPhasePair, float>::first);
	const auto shape_type = [this](ShapeID id) -> std::optional<ShapeType> {
		if (id.slot >= m_shapes.size() || !m_shapes[id.slot].occupied) {
			return std::nullopt;
		}
		return m_shapes[id.slot].shape.type;
	};
	const auto island_of = [](BodyID id) { return id.slot < body_island.size() ? body_island[id.slot] : k_debug_no_island; };
	snap.manifolds.clear();
	snap.manifolds_truncated = m_manifolds.size() > k_debug_max_manifold_rows;
	const size_t manifold_rows = std::min(m_manifolds.size(), k_debug_max_manifold_rows);
	snap.manifolds.reserve(manifold_rows);
	for (size_t m = 0; m < manifold_rows; ++m) {
		const Manifold& manifold = m_manifolds[m];
		DebugManifoldRow row;
		row.pair = manifold.pair;
		const auto type_a = shape_type(manifold.pair.a.shape);
		const auto type_b = shape_type(manifold.pair.b.shape);
		if (type_a && type_b) {
			row.type = pairType(*type_a, *type_b);
		}
		row.contacts = manifold.contact_count;
		for (size_t c = 0; c < manifold.contact_count && c < manifold.contacts.size(); ++c) {
			row.max_penetration = std::max(row.max_penetration, manifold.contacts[c].penetration);
		}
		auto it = std::ranges::lower_bound(pair_impulse, manifold.pair, {}, &std::pair<BroadPhasePair, float>::first);
		for (; it != pair_impulse.end() && it->first == manifold.pair; ++it) {
			row.normal_impulse += it->second;
		}
		row.island = island_of(manifold.pair.a.body);
		if (row.island == k_debug_no_island) {
			row.island = island_of(manifold.pair.b.body);
		}
		snap.manifolds.push_back(row);
	}

	// Why each awake dynamic body is still awake, from the flags updateSleeping left this tick
	const float sleep_delay = std::max(tunables().sleep_delay, 1.0e-6f);
	const auto flag = [](const std::vector<uint8_t>& flags, size_t slot) { return slot < flags.size() && flags[slot] != 0; };
	snap.awake_reasons = {};
	snap.awake.clear();
	for (uint32_t slot = 0; slot < m_bodies.size(); ++slot) {
		const BodySlot& body_slot = m_bodies[slot];
		const Body& body = body_slot.body;
		if (!body_slot.occupied || !body.enabled || !body.awake || body.type != BodyType::dynamic_body) {
			continue;
		}
		AwakeReason reason = AwakeReason::joint_group;
		if (!body.allow_sleep) {
			reason = AwakeReason::sleep_disabled;
		} else if (flag(m_sleep_moving, slot)) {
			reason = AwakeReason::moving;
		} else if (body.gravity_scale != 0.0f && !flag(m_body_supported, slot)) {
			reason = AwakeReason::unsupported;
		} else if (flag(m_sleep_blocked, slot)) {
			reason = AwakeReason::moving_neighbor;
		} else if (body.sleep_timer < sleep_delay) {
			reason = AwakeReason::settling;
		}
		++snap.awake_reasons[static_cast<size_t>(reason)];
		if (snap.awake.size() < k_debug_max_awake_rows) {
			snap.awake.push_back({
			  .body = {.slot = slot, .generation = body_slot.generation},
			  .reason = reason,
			  .position = body.position,
			  .linear_speed = glm::length(body.linear_velocity),
			  .angular_speed = glm::length(body.angular_velocity),
			  .settled = std::min(body.sleep_timer / sleep_delay, 1.0f)
			});
		}
	}
	if (const std::optional<BodyID> body = debugSelectedBody(); body && tryGetBody(*body) == nullptr) {
		setDebugSelectedBody(std::nullopt);
	}

	std::scoped_lock lock {m_debug_mutex};
	std::swap(m_debug_snapshot, m_debug_scratch);
	m_debug_captured = true;
}
#endif

auto debugColor(const Body& body) -> glm::vec4 {
	glm::vec4 color = k_fixed;
	switch (body.type) {
		case BodyType::static_body: color = k_fixed; break;
		case BodyType::kinematic_body: color = k_kinematic; break;
		case BodyType::dynamic_body: color = body.awake ? k_awake : k_asleep; break;
	}
	if (!body.enabled) {
		color.a *= 0.3F;
	}
	return color;
}

void Simulator::drawDebugVisuals() const {
	const PhysicsParams& params = tunables();
	bool wanted = params.draw_shapes || params.draw_bounds || params.draw_contacts || params.draw_velocity || params.draw_centers;
#if defined(TOAST_DEV_TOOLS)
	// The selection belongs to the window, closing it drops the highlight
	const std::optional<BodyID> selected = params.debug_window ? debugSelectedIsland() : std::nullopt;
	const bool island_colors = params.draw_shapes && params.debug_shape_color == 1;
	const bool batch_colors = params.draw_contacts && params.debug_contact_color == 1;
	const bool need_islands = island_colors || params.debug_draw_islands || selected.has_value();
	const std::optional<BodyID> selected_body = params.debug_window ? debugSelectedBody() : std::nullopt;
	wanted = wanted || need_islands || params.debug_draw_impulses || selected_body.has_value();
#endif
	if (!wanted || renderer::VulkanRenderer::instance == nullptr) {
		return;
	}
	ZoneScopedN("physics::DrawDebug");

	if (!renderer::VulkanRenderer::instance->debugDrawEnabled()) {
		renderer::VulkanRenderer::instance->setDebugDrawEnabled(true);
	}

#if defined(TOAST_DEV_TOOLS)
	// Same thread as tick so m_islands is the last tick's, valid until the next one
	static thread_local std::vector<uint32_t> body_island;
	static thread_local std::vector<AABB> island_bounds;
	uint32_t selected_index = k_debug_no_island;
	if (need_islands) {
		fillBodyIslands(m_islands, body_island);
		island_bounds.assign(
		    m_islands.size(),
		    AABB {.min = glm::vec3(std::numeric_limits<float>::max()), .max = glm::vec3(std::numeric_limits<float>::lowest())}
		);
		for (size_t i = 0; selected && i < m_islands.size(); ++i) {
			if (m_islands[i].sort_key == *selected) {
				selected_index = static_cast<uint32_t>(i);
			}
		}
	}
#endif

	const auto body_of = [this](const Shape& shape) -> const Body* {
		if (shape.owner.slot >= m_bodies.size() || !m_bodies[shape.owner.slot].occupied) {
			return nullptr;
		}
		return &m_bodies[shape.owner.slot].body;
	};

	for (const ShapeSlot& slot : m_shapes) {
		if (!slot.occupied || !slot.shape.enabled) {
			continue;
		}
		const Shape& shape = slot.shape;
		const Body* body = body_of(shape);
		if (body == nullptr) {
			continue;
		}
		glm::vec4 color = debugColor(*body);
#if defined(TOAST_DEV_TOOLS)
		if (need_islands) {
			const uint32_t island = shape.owner.slot < body_island.size() ? body_island[shape.owner.slot] : k_debug_no_island;
			if (island != k_debug_no_island) {
				if (island_colors) {
					color = glm::vec4(glm::vec3(debugIslandColor(island)), color.a);
				}
				const AABB shape_bounds = worldShapeBounds(*body, shape);
				island_bounds[island].min = glm::min(island_bounds[island].min, shape_bounds.min);
				island_bounds[island].max = glm::max(island_bounds[island].max, shape_bounds.max);
			}
			if (selected_index != k_debug_no_island && island != selected_index) {
				color.a *= 0.15F;
			}
		}
		if (selected_body && shape.owner == *selected_body) {
			const AABB bounds = worldShapeBounds(*body, shape).expanded(0.05F);
			debug::drawBox(bounds.min, bounds.max, k_selected);
		}
#endif

		if (params.draw_bounds) {
			const AABB bounds = worldShapeBounds(*body, shape);
			debug::drawBox(bounds.min, bounds.max, k_bounds);
		}

		if (params.draw_shapes) {
			const glm::vec3 center = body->position + (body->rotation * shape.getLocalCenter());
			const glm::quat rotation = glm::normalize(body->rotation * shape.getLocalRotation());
			const glm::mat4 placed = glm::translate(glm::mat4(1.0F), center) * glm::mat4_cast(rotation);
			switch (shape.type) {
				case ShapeType::sphere: debug::drawSphere(center, shape.sphere.radius, color, 16); break;
				case ShapeType::box: debug::drawShapeBox(glm::scale(placed, shape.box.size), color, false); break;
				case ShapeType::capsule: debug::drawCapsule(placed, shape.capsule.radius, shape.capsule.height, color, false); break;
				case ShapeType::voxel: {
					const glm::vec3 middle = 0.5F * (shape.voxel.local_bounds.min + shape.voxel.local_bounds.max);
					const glm::vec3 half = 0.5F * (shape.voxel.local_bounds.max - shape.voxel.local_bounds.min);
					debug::drawOrientedBox(glm::translate(placed, middle), half, color);
					break;
				}
			}
		}
	}

	if (params.draw_centers || params.draw_velocity) {
		const float scale = params.velocity_scale;
		for (const BodySlot& slot : m_bodies) {
			if (!slot.occupied || !slot.body.enabled || slot.body.type == BodyType::static_body) {
				continue;
			}
			const Body& body = slot.body;
			const glm::vec3 center = body.worldCenterOfMass();
			if (params.draw_centers) {
				debug::drawSphere(center, 0.04F, k_center, 8);
			}
			if (params.draw_velocity && body.awake && glm::dot(body.linear_velocity, body.linear_velocity) > 1.0e-6F) {
				debug::drawArrow(center, center + (body.linear_velocity * scale), k_velocity, 0.08F);
			}
		}
	}

#if defined(TOAST_DEV_TOOLS)
	for (size_t i = 0; i < island_bounds.size() && need_islands; ++i) {
		const AABB& bounds = island_bounds[i];
		if (bounds.min.x > bounds.max.x) {
			continue;
		}
		if (i == selected_index) {
			debug::drawBox(bounds.min, bounds.max, k_selected);
		} else if (params.debug_draw_islands) {
			debug::drawBox(bounds.min, bounds.max, debugIslandColor(static_cast<uint32_t>(i)));
		}
	}
#endif

	if (params.draw_contacts) {
		const float length = params.contact_normal_length;
#if defined(TOAST_DEV_TOOLS)
		if (batch_colors) {
			// Contacts in one batch share a hue, the solver runs a batch in parallel and batches one after another
			for (const SimulationIsland& island : m_islands) {
				for (size_t k = 0; k < island.constraints.size(); ++k) {
					const Constraint& constraint = island.constraints[k];
					const auto batch =
					    static_cast<uint32_t>(std::ranges::upper_bound(island.batch_offsets, k) - island.batch_offsets.begin());
					const glm::vec4 color = debugIslandColor(batch > 0 ? batch - 1 : 0);
					debug::drawSphere(constraint.contact_point, std::max(0.03F, constraint.penetration), color, 8);
					debug::drawLine(constraint.contact_point, constraint.contact_point + (constraint.normal * length), color);
				}
			}
		} else
#endif
		{
			for (const Manifold& manifold : m_manifolds) {
				for (size_t i = 0; i < manifold.contact_count && i < manifold.contacts.size(); ++i) {
					const glm::vec3 point = manifold.contacts[i].position;
					debug::drawSphere(point, std::max(0.03F, manifold.contacts[i].penetration), k_contact, 8);
					debug::drawLine(point, point + (manifold.normal * length), k_contact);
				}
			}
		}
	}

#if defined(TOAST_DEV_TOOLS)
	if (params.debug_draw_impulses) {
		const float scale = params.debug_impulse_scale;
		for (const SimulationIsland& island : m_islands) {
			for (const Constraint& constraint : island.constraints) {
				if (constraint.accumulated_normal_impulse <= 0.0F) {
					continue;
				}
				const glm::vec3 point = constraint.contact_point;
				debug::drawArrow(point, point + (constraint.normal * constraint.accumulated_normal_impulse * scale), k_impulse, 0.05F);
			}
		}
	}
#endif
}

}

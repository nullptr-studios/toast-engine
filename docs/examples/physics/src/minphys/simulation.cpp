/**
 * @file simulation.cpp
 * @brief Integration on the wave executor, sweep-and-prune, and a one-pass penetration fix.
 */

#include "minphys/simulation.hpp"

#include "minphys/settings.hpp"

#include <algorithm>
#include <glm/common.hpp>
#include <toast/world/node_owner.hpp>
#include <toast/world/wave_executor.hpp>

namespace minphys {

auto Simulation::get() -> Simulation& {
	static Simulation simulation;
	return simulation;
}

void Simulation::add(toast::Box<RigidBox> node) {
	std::scoped_lock lock(m_pending_mutex);
	m_pending.push_back(std::move(node));
}

// end() can run on whichever thread tears the tree down, so removal is queued like add() and
// applied at the start of the next step, on the main thread
void Simulation::remove(const RigidBox* node) {
	std::scoped_lock lock(m_pending_mutex);
	std::erase_if(m_pending, [node](const toast::Box<RigidBox>& b) { return !b.exists() || &*b == node; });
	m_removed.push_back(node);
}

void Simulation::clear() {
	m_bodies.clear();
	m_pairs.clear();
	std::scoped_lock lock(m_pending_mutex);
	m_pending.clear();
	m_removed.clear();
}

//! [adopt]
void Simulation::adoptPending() {
	std::vector<toast::Box<RigidBox>> pending;
	std::vector<const RigidBox*> removed;
	{
		std::scoped_lock lock(m_pending_mutex);
		pending.swap(m_pending);
		removed.swap(m_removed);
	}
	// compares addresses only, so it's fine that the node may already be gone
	std::erase_if(m_bodies, [&](const Body& b) { return std::ranges::find(removed, b.address) != removed.end(); });

	for (auto& node : pending) {
		if (!node.exists()) {
			continue;
		}
		Body body;
		body.position = body.previous = node->world_position;
		body.velocity = node->velocity;
		body.half_extents = node->half_extents * node->world_scale;
		body.restitution = node->restitution;
		body.is_static = node->is_static;
		body.address = &*node;
		body.node = std::move(node);
		m_bodies.push_back(std::move(body));
	}

	// a box whose node died without end() (its owner went away) drops out here
	std::erase_if(m_bodies, [](const Body& b) { return !b.node.exists(); });

	// boxes in an editor workspace that isn't playing stay where the designer put them
	for (Body& body : m_bodies) {
		toast::INodeOwner* owner = body.node->owner();
		body.advancing = owner != nullptr && owner->isAdvancing();
		body.owner = owner;
	}
}

//! [adopt]

//! [integrate]
void Simulation::integrate(f32 dt) {
	const glm::vec3 gravity = settings().gravity;

	// one plain job per body: no Lua, so every job can run on any worker at the same time
	std::vector<toast::_detail::WaveJob> jobs(m_bodies.size());
	for (usize i = 0; i < jobs.size(); ++i) {
		jobs[i].items = {i};
	}

	auto run = [&](usize i) {
		Body& b = m_bodies[i];
		b.previous = b.position;
		if (b.is_static || !b.advancing) {
			return;
		}
		b.velocity += gravity * dt;    // semi-implicit Euler: velocity first, then position
		b.position += b.velocity * dt;
	};
	toast::_detail::runJobs(jobs, m_bodies.size(), run, {.non_blocking = false, .label = "minphys integrate"});
}

//! [integrate]

//! [broadphase]
void Simulation::broadphase() {
	m_order.resize(m_bodies.size());
	for (usize i = 0; i < m_order.size(); ++i) {
		m_order[i] = i;
	}
	auto min_x = [this](usize i) { return m_bodies[i].position.x - m_bodies[i].half_extents.x; };
	auto max_x = [this](usize i) { return m_bodies[i].position.x + m_bodies[i].half_extents.x; };

	// sort by the left edge; boxes barely move between steps, so an insertion sort over last
	// step's order would be close to linear here, but std::ranges::sort is plenty for thousands
	std::ranges::sort(m_order, {}, min_x);

	m_pairs.clear();
	for (usize a = 0; a < m_order.size(); ++a) {
		const usize i = m_order[a];
		for (usize b = a + 1; b < m_order.size(); ++b) {
			const usize j = m_order[b];
			if (min_x(j) > max_x(i)) {
				break;    // sorted by min x: nothing further along can touch i
			}
			const Body& p = m_bodies[i];
			const Body& q = m_bodies[j];
			if ((p.is_static || !p.advancing) && (q.is_static || !q.advancing)) {
				continue;    // two things that can't move have nothing to resolve
			}
			if (p.owner != q.owner) {
				continue;    // different trees: the editing tab's copy of a scene is not an obstacle in play
			}
			const glm::vec3 gap = glm::abs(p.position - q.position) - (p.half_extents + q.half_extents);
			if (gap.y < 0.0F && gap.z < 0.0F) {
				m_pairs.emplace_back(i, j);
			}
		}
	}
}

//! [broadphase]

//! [resolve]
void Simulation::resolve() {
	for (auto [i, j] : m_pairs) {
		Body& p = m_bodies[i];
		Body& q = m_bodies[j];
		const glm::vec3 delta = q.position - p.position;
		const glm::vec3 overlap = (p.half_extents + q.half_extents) - glm::abs(delta);
		if (overlap.x <= 0.0F || overlap.y <= 0.0F || overlap.z <= 0.0F) {
			continue;    // an earlier pair already pushed them apart
		}

		// push out along the axis of least overlap
		int axis = 0;
		if (overlap.y < overlap[axis]) {
			axis = 1;
		}
		if (overlap.z < overlap[axis]) {
			axis = 2;
		}
		const f32 sign = delta[axis] < 0.0F ? -1.0F : 1.0F;

		const bool p_moves = !p.is_static && p.advancing;
		const bool q_moves = !q.is_static && q.advancing;
		const f32 share = (p_moves && q_moves) ? 0.5F : 1.0F;
		const f32 bounce = std::max(p.restitution, q.restitution);

		if (p_moves) {
			p.position[axis] -= sign * overlap[axis] * share;
			if (p.velocity[axis] * sign > 0.0F) {
				p.velocity[axis] *= -bounce;
			}
		}
		if (q_moves) {
			q.position[axis] += sign * overlap[axis] * share;
			if (q.velocity[axis] * sign < 0.0F) {
				q.velocity[axis] *= -bounce;
			}
		}
	}
}

//! [resolve]

//! [step]
void Simulation::step(f32 dt) {
	adoptPending();
	if (settings().paused) {
		return;
	}
	integrate(dt);
	broadphase();
	resolve();
}

//! [step]

//! [present]
void Simulation::present(f32 alpha) {
	for (Body& body : m_bodies) {
		if (body.is_static || !body.advancing || !body.node.exists()) {
			continue;
		}
		body.node->world_position = glm::mix(body.previous, body.position, alpha);
		body.node->velocity = body.velocity;
	}
}

//! [present]

}

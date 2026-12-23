/**
 * @file simulation.hpp
 * @brief The whole physics system: a list of bodies, a fixed step and an interpolated write-back.
 */

#pragma once

#include "minphys/rigid_box.hpp"

#include <glm/vec3.hpp>
#include <mutex>
#include <toast/world/box.hpp>
#include <utility>
#include <vector>

namespace minphys {

//! [body]
/// What the simulation keeps per box. The node only sees the result.
struct Body {
	toast::Box<RigidBox> node;
	const RigidBox* address = nullptr;    ///< For matching end() calls; never dereferenced
	glm::vec3 position {0.0F};            ///< At the last fixed step
	glm::vec3 previous {0.0F};            ///< At the step before, for interpolation
	glm::vec3 velocity {0.0F};
	glm::vec3 half_extents {0.5F};
	f32 restitution = 0.2F;
	bool is_static = false;
	bool advancing = false;         ///< False for boxes in an editor workspace that isn't playing
	const void* owner = nullptr;    ///< The tree the box lives in; boxes only touch boxes of the same tree
};

//! [body]

class Simulation {
public:
	static auto get() -> Simulation&;

	void add(toast::Box<RigidBox> node);
	void remove(const RigidBox* node);

	/// One fixed step of `dt` seconds. Main thread, from the extension's fixedTick().
	void step(f32 dt);
	/// Writes interpolated positions back to the nodes. Main thread, from the extension's tick().
	void present(f32 alpha);

	void clear();

	[[nodiscard]]
	auto bodyCount() const -> usize {
		return m_bodies.size();
	}

	[[nodiscard]]
	auto lastPairCount() const -> usize {
		return m_pairs.size();
	}

private:
	void adoptPending();
	void integrate(f32 dt);
	void broadphase();
	void resolve();

	std::mutex m_pending_mutex;
	std::vector<toast::Box<RigidBox>> m_pending;     ///< Added since the last step
	std::vector<const RigidBox*> m_removed;          ///< Removed since the last step

	std::vector<Body> m_bodies;
	std::vector<usize> m_order;                      ///< Body indices sorted by min x
	std::vector<std::pair<usize, usize>> m_pairs;    ///< Overlapping pairs from the last broadphase
};

}

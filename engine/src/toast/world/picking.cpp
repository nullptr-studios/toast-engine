/**
 * @file picking.cpp
 * @ingroup api_world
 */

#include "picking.hpp"

#include <algorithm>
#include <mutex>
#include <toast/module.hpp>
#include <toast/module_registry.hpp>
#include <vector>

namespace toast::picking {

namespace _detail {

/// A registered picker and the module it came from
struct Entry {
	u64 id = 0;         ///< Handle returned by add()
	ModuleId module;    ///< Registering module; its unload removes the entry
	Picker picker;      ///< The callback
};

/// Registry state
struct State {
	std::mutex mutex;              ///< Guards everything below
	std::vector<Entry> entries;    ///< Registered pickers, in registration order
	u64 next_id = 1;               ///< Next id to hand out
	bool hooked = false;           ///< Whether the module-unload hook is installed
};

/**
 * @brief Returns the registry, created on first use
 * @return The state, leaked on purpose so it outlives other statics during unload
 */
static auto state() -> State& {
	// never destroyed other statics use it while unloading
	static State& s = *new State;
	return s;
}

}

using namespace _detail;

auto add(Picker picker) -> u64 {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	if (!s.hooked) {
		s.hooked = true;
		// owned by the engine: onModuleUnload would tie the step to whichever module added the first
		// picker, and it would vanish with that module, leaving every other module's pickers behind
		modules::onUnload("picking", 0, [](ModuleId module) {
			auto& st = state();
			std::scoped_lock inner(st.mutex);
			std::erase_if(st.entries, [&](const Entry& e) { return e.module == module; });
		});
	}
	const u64 id = s.next_id++;
	s.entries.push_back({id, currentModule(), std::move(picker)});
	return id;
}

void remove(u64 id) {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	std::erase_if(s.entries, [&](const Entry& e) { return e.id == id; });
}

auto pick(const Box<Node>& root, glm::vec3 origin, glm::vec3 direction, f32 slack) -> std::optional<Hit> {
	// copied so a picker can add or remove pickers while it runs
	std::vector<Picker> pickers;
	{
		auto& s = state();
		std::scoped_lock lock(s.mutex);
		for (const Entry& e : s.entries) {
			pickers.push_back(e.picker);
		}
	}

	// keep the best hit so far
	// - Same priority: nearer wins
	// - Higher priority: wins unless more than `slack` further
	// - Lower priority: must be more than `slack` nearer, ties keep the earlier picker's hit
	std::optional<Hit> best;
	for (const Picker& picker : pickers) {
		std::optional<Hit> hit = picker(root, origin, direction);
		if (!hit.has_value() || !hit->node.exists()) {
			continue;
		}
		if (!best.has_value()) {
			best = std::move(hit);
			continue;
		}
		const bool higher = hit->priority > best->priority;
		const bool lower = hit->priority < best->priority;
		bool better = hit->t < best->t;
		if (higher) {
			better = hit->t <= best->t + slack;
		} else if (lower) {
			better = hit->t + slack < best->t;
		}
		if (better) {
			best = std::move(hit);
		}
	}
	return best;
}

}

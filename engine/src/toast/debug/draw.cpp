/**
 * @file draw.cpp
 * @ingroup api_debugdraw
 */

#include "draw.hpp"

#include <algorithm>
#include <mutex>
#include <toast/module_registry.hpp>
#include <toast/world/node_3d.hpp>
#include <vector>

namespace toast::debug {

namespace _detail {

/// One registered drawer
struct Entry {
	Node3D* node;       ///< The node; not owned
	Drawer drawer;      ///< The callback
	ModuleId module;    ///< Module that registered it, for unload cleanup
};

/// Drawer list state
struct State {
	std::mutex mutex;              ///< Guards drawers
	std::vector<Entry> drawers;    ///< At most one entry per node
	bool hooked = false;           ///< Whether the module unload hook (order 10) is installed
};

/**
 * @brief Returns the state; leaked so it outlives module unload hooks
 * @return The state
 */
static auto state() -> State& {
	static State& s = *new State;
	return s;
}

}

using namespace _detail;

void addDrawer(Node3D* node, Drawer drawer) {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	if (!s.hooked) {
		s.hooked = true;
		modules::onUnload("debug drawers", 10, [](ModuleId id) {
			auto& st = state();
			std::scoped_lock l(st.mutex);
			std::erase_if(st.drawers, [&](const Entry& e) { return e.module == id; });
		});
	}
	std::erase_if(s.drawers, [&](const Entry& e) { return e.node == node; });
	s.drawers.push_back({node, drawer, currentModule()});
}

void removeDrawer(Node3D* node) {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	std::erase_if(s.drawers, [&](const Entry& e) { return e.node == node; });
}

void runDrawers(const INodeOwner* owner, const INodeOwner* secondary) {
	if (!enabled()) {
		return;
	}
	std::vector<Entry> copy;
	{
		auto& s = state();
		std::scoped_lock lock(s.mutex);
		copy = s.drawers;
	}
	for (const auto& e : copy) {
		if (owner != nullptr && e.node->owner() != owner && (secondary == nullptr || e.node->owner() != secondary)) {
			continue;
		}
		e.drawer(*e.node);
	}
}

}

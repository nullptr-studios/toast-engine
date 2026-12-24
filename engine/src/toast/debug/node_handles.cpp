/**
 * @file node_handles.cpp
 * @ingroup api_debugdraw
 */

#include "node_handles.hpp"

#include <algorithm>
#include <mutex>
#include <toast/module_registry.hpp>
#include <vector>

namespace toast::gizmo {

namespace _detail {

/// One registration
struct Entry {
	std::function<bool(Node&)> matches;       ///< Type test
	std::unique_ptr<INodeHandles> handles;    ///< The implementation
	ModuleId module;                          ///< Registering module
};

/// Registry state
struct State {
	std::mutex mutex;              ///< Guards entries
	std::vector<Entry> entries;    ///< In registration order; first match wins
	bool hooked = false;           ///< Whether the unload hook (order 20) is installed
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

void _detail::registerHandles(std::function<bool(Node&)> matches, std::unique_ptr<INodeHandles> handles) {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	if (!s.hooked) {
		s.hooked = true;
		modules::onUnload("node handles", 20, [](ModuleId id) {
			auto& st = state();
			std::scoped_lock l(st.mutex);
			std::erase_if(st.entries, [&](const Entry& e) { return e.module == id; });
		});
	}
	s.entries.push_back({std::move(matches), std::move(handles), currentModule()});
}

auto nodeHandlesFor(Node& node) -> INodeHandles* {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	for (const auto& e : s.entries) {
		if (e.matches(node)) {
			return e.handles.get();
		}
	}
	return nullptr;
}

}

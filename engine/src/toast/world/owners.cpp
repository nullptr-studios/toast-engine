/**
 * @file owners.cpp
 * @ingroup api_world
 */

#include "owners.hpp"

#include "owners_internal.hpp"

#include <algorithm>
#include <mutex>
#include <ranges>
#include <toast/module_registry.hpp>
#include <toast/world/node_owner.hpp>
#include <vector>

namespace toast::owners {

namespace _detail {

/// One registered owner
struct Entry {
	UID handle;                           ///< Handle returned by add()
	std::unique_ptr<INodeOwner> owner;    ///< The owner; null once moved out for destruction
	ModuleId module;                      ///< Module that registered it
	bool doomed = false;                  ///< Set by remove(); reap() destroys it
};

/// Registry state
struct State {
	std::recursive_mutex mutex;    ///< Recursive because forEach() callbacks may call back into the registry
	std::vector<Entry> owners;     ///< Registered owners in order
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

auto add(std::unique_ptr<INodeOwner> owner) -> UID {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	if (!s.hooked) {
		s.hooked = true;
		// owners go first their nodes use the module types
		modules::onUnload("node owners", 1, [](ModuleId id) {
			std::vector<std::unique_ptr<INodeOwner>> dying;
			{
				auto& st = state();
				std::scoped_lock l(st.mutex);
				for (auto& e : st.owners) {
					if (e.module == id) {
						dying.push_back(std::move(e.owner));
					}
				}
				std::erase_if(st.owners, [](const Entry& e) { return e.owner == nullptr; });
			}
			dying.clear();
		});
	}
	const UID handle = UID::make();
	s.owners.push_back({handle, std::move(owner), currentModule()});
	return handle;
}

void remove(UID handle) {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	for (auto& e : s.owners) {
		if (e.handle == handle) {
			e.doomed = true;
		}
	}
}

auto find(UID handle) -> INodeOwner* {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	auto it = std::ranges::find_if(s.owners, [&](const Entry& e) { return e.handle == handle && !e.doomed; });
	return it != s.owners.end() ? it->owner.get() : nullptr;
}

void forEach(const std::function<void(UID handle, INodeOwner& owner)>& fn) {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	for (auto& owner : s.owners) {
		if (!owner.doomed && owner.owner) {
			ModuleScope scope(owner.module);
			fn(owner.handle, *owner.owner);
		}
	}
}

void reap() {
	ZoneScoped;

	// move the doomed owners out under the lock, destroy them after it's released
	// an owner's destructor tears down nodes, which can run code that calls back into the registry
	std::vector<std::unique_ptr<INodeOwner>> dying;
	{
		auto& s = state();
		std::scoped_lock lock(s.mutex);
		for (auto& e : s.owners) {
			if (e.doomed) {
				dying.push_back(std::move(e.owner));
			}
		}
		std::erase_if(s.owners, [](const Entry& e) { return e.owner == nullptr; });
	}
}

void clear() {
	std::vector<std::unique_ptr<INodeOwner>> dying;
	{
		auto& s = state();
		std::scoped_lock lock(s.mutex);
		for (auto& owner : std::views::reverse(s.owners)) {
			dying.push_back(std::move(owner.owner));
		}
		s.owners.clear();
	}
}

}

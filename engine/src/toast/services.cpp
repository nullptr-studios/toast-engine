/**
 * @file services.cpp
 * @ingroup api_services
 */

#include "services.hpp"

#include <map>
#include <mutex>
#include <string>
#include <toast/log.hpp>
#include <toast/module_registry.hpp>

namespace toast::services::_detail {

/// One named service slot, lives in a std::map node, so its address never moves
struct Slot {
	std::atomic<void*> impl {nullptr};    ///< Current provider, or null
	ModuleId module;                      ///< Module that provided it last
};

/// All slots plus the lock that guards the map (not the atomics)
struct State {
	std::mutex mutex;                                  ///< Guards slots and hooked
	std::map<std::string, Slot, std::less<>> slots;    ///< Slots by service name
	bool hooked = false;                               ///< True once the unload step is registered
};

/**
 * @brief Returns the registry state
 * @return The state
 */
static auto state() -> State& {
	// leaked on purpose other statics use it during unload
	static State& s = *new State;
	return s;
}

/**
 * @brief Finds or creates slot @p name, the caller holds `s.mutex`
 *
 * The first call also registers the "services" unload step at order 0, which
 * nulls every slot owned by the unloading module before anything else runs.
 *
 * @param s     The state
 * @param name  Service name
 * @return The slot
 */
static auto slotLocked(State& s, std::string_view name) -> Slot& {
	auto it = s.slots.find(name);
	if (it == s.slots.end()) {
		it = s.slots.try_emplace(std::string(name)).first;
	}
	if (!s.hooked) {
		s.hooked = true;
		// first to go since providers die with their module
		modules::onUnload("services", 0, [](ModuleId id) {
			auto& st = state();
			std::scoped_lock lock(st.mutex);
			for (auto& [service, slot] : st.slots) {
				if (slot.module == id && slot.impl.load() != nullptr) {
					TOAST_TRACE("Services", "{} is no longer provided", service);
					slot.impl.store(nullptr, std::memory_order_release);
				}
			}
		});
	}
	return it->second;
}

auto slot(std::string_view name) noexcept -> std::atomic<void*>& {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	return slotLocked(s, name).impl;
}

void provide(std::string_view name, void* impl, ModuleId module) noexcept {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	Slot& slot = slotLocked(s, name);
	if (slot.impl.load() != nullptr && slot.module != module) {
		TOAST_WARN("Services", "{} is provided by two modules, the last one wins", name);
	}
	slot.module = module;
	slot.impl.store(impl, std::memory_order_release);
	TOAST_INFO("Services", "{} is now provided by module {}", name, module.value);
}

void withdraw(std::string_view name, const void* impl) noexcept {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	Slot& slot = slotLocked(s, name);
	if (slot.impl.load() == impl) {
		slot.impl.store(nullptr, std::memory_order_release);
	}
}

}

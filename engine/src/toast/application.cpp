/**
 * @file application.cpp
 * @ingroup api_core
 */

#include "application.hpp"

#include "application_stack.hpp"

#include <algorithm>
#include <toast/log.hpp>
#include <toast/module_registry.hpp>
#include <vector>

namespace toast {

namespace _detail {

/// One slot on the layer stack
struct LayerEntry {
	std::unique_ptr<ApplicationLayer> layer;    ///< The owned layer
	ModuleId module;                            ///< The module that pushed it
};

/// The whole stack plus a flag for the one-time unload hook
struct Stack {
	std::vector<LayerEntry> layers;    ///< Bottom of the stack first
	bool hooked = false;               ///< True once the "application layers" unload step is registered
};

/**
 * @brief Returns the process-wide layer stack
 * @return The stack, created on first use
 */
static auto stack() -> Stack& {
	static Stack s;
	return s;
}

/**
 * @brief Takes an entry off the stack
 *
 * The entry is moved out and erased before `onPop()` runs, so a layer that
 * pushes or pops other layers from `onPop()` doesn't invalidate @p it.
 *
 * @param s   The stack
 * @param it  The entry to remove
 */
static void popEntry(Stack& s, std::vector<LayerEntry>::iterator it) {
	auto entry = std::move(*it);
	s.layers.erase(it);
	ModuleScope scope(entry.module);
	TOAST_TRACE("Application", "Popping layer {}", entry.layer->name());
	entry.layer->onPop();
}

}

using namespace _detail;

auto pushLayer(std::unique_ptr<ApplicationLayer> layer) -> ApplicationLayer* {
	auto& s = stack();
	if (!s.hooked) {
		s.hooked = true;
		// layers go before anything they could still be using
		modules::onUnload("application layers", 5, [](ModuleId id) {
			auto& st = stack();
			for (auto it = st.layers.end(); it != st.layers.begin();) {
				--it;
				if (it->module == id) {
					popEntry(st, it);
					it = st.layers.end();
				}
			}
		});
	}

	auto* raw = layer.get();
	s.layers.push_back({std::move(layer), currentModule()});
	TOAST_TRACE("Application", "Pushed layer {}", raw->name());
	raw->onPush();
	return raw;
}

void popLayer(ApplicationLayer* layer) {
	auto& s = stack();
	auto it = std::ranges::find_if(s.layers, [&](const LayerEntry& e) { return e.layer.get() == layer; });
	if (it == s.layers.end()) {
		TOAST_WARN("Application", "Popping a layer that is not on the stack");
		return;
	}
	popEntry(s, it);
}

namespace layers {

void tick() {
	ZoneScoped;
	auto& s = stack();
	for (auto& layer : s.layers) {
		ModuleScope scope(layer.module);
		layer.layer->tick();
	}
}

void fixedTick() {
	auto& s = stack();
	for (auto& layer : s.layers) {
		ModuleScope scope(layer.module);
		layer.layer->fixedTick();
	}
}

void clear() {
	auto& s = stack();
	while (!s.layers.empty()) {
		popEntry(s, std::prev(s.layers.end()));
	}
}

}

}

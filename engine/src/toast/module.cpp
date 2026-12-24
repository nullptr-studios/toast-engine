/**
 * @file module.cpp
 * @ingroup api_core
 */

#include "module_registry.hpp"

#include <algorithm>
#include <atomic>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <toast/log.hpp>
#include <vector>

namespace toast {

namespace _detail {
static thread_local ModuleId current_module = engine_module;    ///< The calling thread's module, set by ModuleScope
static std::atomic<u32> next_module = 1;                        ///< Next id allocate() hands out

/// One registered unload step
struct Step {
	std::string name;                         ///< Label for trace logs
	i32 order;                                ///< Sort key; lower runs first
	std::function<void(ModuleId)> cleanup;    ///< The step itself
	ModuleId owner = engine_module;           ///< Module whose unload removes this step
};

/**
 * @brief Returns the step list, kept sorted by order
 *
 * Leaked on purpose: other statics unregister during process exit and must
 * still find it
 *
 * @return The list
 */
static auto steps() -> std::vector<Step>& {
	static std::vector<Step>& s = *new std::vector<Step>;
	return s;
}

/**
 * @brief Returns the mutex that guards steps() and the namespace map, leaked like steps()
 * @return The mutex
 */
static auto stepsMutex() -> std::mutex& {
	static std::mutex& m = *new std::mutex;
	return m;
}

/**
 * @brief Inserts a step and re-sorts the list (stable, so equal orders keep registration order)
 * @param name     Label
 * @param order    Sort key
 * @param cleanup  The step
 * @param owner    Module that owns the step
 */
static void addStep(std::string_view name, i32 order, std::function<void(ModuleId)> cleanup, ModuleId owner) {
	std::scoped_lock lock(stepsMutex());
	auto& s = steps();
	s.push_back({std::string(name), order, std::move(cleanup), owner});
	std::ranges::stable_sort(s, {}, &Step::order);
}
}

using namespace _detail;

void onModuleUnload(std::string_view name, i32 order, std::function<void(ModuleId)> cleanup) {
	// drop the closure before its library unloads
	addStep(name, order, std::move(cleanup), current_module);
}

auto currentModule() noexcept -> ModuleId {
	return current_module;
}

ModuleScope::ModuleScope(ModuleId id) noexcept : m_previous(current_module) {
	current_module = id;
}

ModuleScope::~ModuleScope() {
	current_module = m_previous;
}

namespace modules {

void onUnload(std::string_view name, i32 order, std::function<void(ModuleId)> cleanup) {
	addStep(name, order, std::move(cleanup), engine_module);
}

void unload(ModuleId id) {
	if (id == engine_module) {
		TOAST_ERROR("Modules", "The engine module cannot be unloaded");
		return;
	}

	std::vector<Step> copy;
	{
		std::scoped_lock lock(stepsMutex());
		copy = steps();
	}
	for (auto& step : copy) {
		TOAST_TRACE("Modules", "Unloading {} of module {}", step.name, id.value);
		step.cleanup(id);
	}
	copy.clear();

	std::vector<Step> dropped;
	{
		std::scoped_lock lock(stepsMutex());
		auto& s = steps();
		for (auto it = s.begin(); it != s.end();) {
			if (it->owner == id) {
				dropped.push_back(std::move(*it));
				it = s.erase(it);
			} else {
				++it;
			}
		}
	}
}

namespace _detail {
/**
 * @brief Returns the module id to namespace map, guarded by stepsMutex(); leaked like steps()
 * @return The map
 */
static auto namespaces() -> std::map<u32, std::string>& {
	static std::map<u32, std::string>& n = *new std::map<u32, std::string>;
	return n;
}
}

using namespace _detail;

void setNamespace(ModuleId id, std::string ns) {
	std::scoped_lock lock(stepsMutex());
	namespaces().insert_or_assign(id.value, std::move(ns));
}

auto namespaceOf(ModuleId id) -> std::string {
	std::scoped_lock lock(stepsMutex());
	auto it = namespaces().find(id.value);
	if (it != namespaces().end()) {
		return it->second;
	}
	return id == engine_module ? "toast" : std::format("module{}", id.value);
}

auto allocate() -> ModuleId {
	return ModuleId {next_module.fetch_add(1)};
}

}

}

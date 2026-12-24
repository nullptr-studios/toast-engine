/**
 * @file reflect_node.cpp
 * @ingroup api_reflection
 */

#include "reflect_node.hpp"

#include <map>
#include <shared_mutex>
#include <string>
#include <toast/log.hpp>
#include <toast/module_registry.hpp>
#include <vector>

namespace toast {

namespace _detail {

/// A registered type
struct Entry {
	const NodeInfo* info;    ///< The info
	ModuleId module;         ///< Registering module
};

/// A registered alias
struct Alias {
	std::string target;    ///< Current type name
	ModuleId module;       ///< Registering module
};

/// Registry state
struct Registry {
	std::shared_mutex mutex;                              ///< Lookups share, registration is exclusive
	std::map<std::string, Entry, std::less<>> types;      ///< By name
	std::map<std::string, Alias, std::less<>> aliases;    ///< Old name to new name
	bool hooked = false;                                  ///< Whether the unload hook is installed
};

/**
 * @brief Returns the registry; leaked so it outlives module unload hooks
 * @return The registry
 */
static auto nodeRegistry() -> Registry& {
	static Registry& r = *new Registry;
	return r;
}

/**
 * @brief Drops a leading `::`
 * @param name  Type name
 * @return The name without it
 */
static auto stripGlobal(std::string_view name) -> std::string_view {
	if (name.starts_with("::")) {
		name.remove_prefix(2);
	}
	return name;
}

}

using namespace _detail;

void NodeRegistry::registerNode(const NodeInfo* info) {
	auto& r = nodeRegistry();
	std::unique_lock lock(r.mutex);
	if (!r.hooked) {
		r.hooked = true;
		// after the worlds dropped their nodes and the assets were evicted
		modules::onUnload("node types", 500, [](ModuleId id) {
			auto& reg = nodeRegistry();
			std::unique_lock l(reg.mutex);
			std::erase_if(reg.types, [&](const auto& pair) { return pair.second.module == id; });
			std::erase_if(reg.aliases, [&](const auto& pair) { return pair.second.module == id; });
		});
	}

	// A base in another module isn't known at compile time, so the generator
	// leaves base_type null and fills base_name. We link it here, which is
	// why load order matters: the module defining the base must load first.
	// base_type is mutable on NodeInfo for exactly this write.
	const ModuleId module = currentModule();
	const auto name = stripGlobal(info->type);

	if (info->base_type == nullptr && !info->base_name.empty()) {
		if (auto it = r.types.find(stripGlobal(info->base_name)); it != r.types.end()) {
			info->base_type = it->second.info;
		} else {
			TOAST_ERROR("Reflection", "{} derives {}, which no loaded module provides", name, info->base_name);
		}
	}
	if (auto it = r.types.find(name); it != r.types.end() && it->second.module != module) {
		TOAST_WARN("Reflection", "Node type {} is registered by two modules, the last one wins", name);
	}
	r.types.insert_or_assign(std::string(name), Entry {info, module});
}

void NodeRegistry::registerAlias(std::string_view old_name, std::string_view new_name) {
	auto& r = nodeRegistry();
	std::unique_lock lock(r.mutex);
	if (!r.hooked) {
		r.hooked = true;
		modules::onUnload("node types", 500, [](ModuleId id) {
			auto& reg = nodeRegistry();
			std::unique_lock l(reg.mutex);
			std::erase_if(reg.types, [&](const auto& pair) { return pair.second.module == id; });
			std::erase_if(reg.aliases, [&](const auto& pair) { return pair.second.module == id; });
		});
	}
	r.aliases.insert_or_assign(std::string(stripGlobal(old_name)), Alias {std::string(stripGlobal(new_name)), currentModule()});
}

auto NodeRegistry::reflect(std::string_view name) -> const NodeInfo* {
	auto& r = nodeRegistry();
	std::shared_lock lock(r.mutex);
	name = stripGlobal(name);
	if (auto it = r.types.find(name); it != r.types.end()) {
		return it->second.info;
	}
	if (auto alias = r.aliases.find(name); alias != r.aliases.end()) {
		if (auto it = r.types.find(alias->second.target); it != r.types.end()) {
			return it->second.info;
		}
	}
	return nullptr;
}

void NodeRegistry::forEachType(const std::function<void(const NodeInfo*)>& fn) {
	std::vector<const NodeInfo*> copy;
	{
		auto& r = nodeRegistry();
		std::shared_lock lock(r.mutex);
		copy.reserve(r.types.size());
		for (const auto& [_, entry] : r.types) {
			copy.push_back(entry.info);
		}
	}
	for (const auto* info : copy) {
		fn(info);
	}
}

auto NodeRegistry::ownerOf(std::string_view name) -> std::optional<ModuleId> {
	auto& r = nodeRegistry();
	std::shared_lock lock(r.mutex);
	auto it = r.types.find(stripGlobal(name));
	return it != r.types.end() ? std::optional {it->second.module} : std::nullopt;
}

}

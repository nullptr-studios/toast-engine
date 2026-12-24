/**
 * @file asset_registry.cpp
 * @ingroup api_assets
 */

#include "asset_registry.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <shared_mutex>
#include <toast/log.hpp>
#include <toast/module_registry.hpp>

namespace assets {

namespace _detail {

/// A registered type and the module that registered it
struct Entry {
	AssetTypeInfo info;        ///< Copy of what was passed to registerType()
	toast::ModuleId module;    ///< toast::currentModule() at registration time
};

/// The registry itself: types by id behind a reader-writer lock
struct Registry {
	std::shared_mutex mutex;    ///< Writers: registerType() and the unload hook; readers: everything else
	std::map<std::string, Entry, std::less<>>
	    types;                  ///< Keyed by type id; transparent comparator so string_view lookups don't allocate
	bool hooked = false;        ///< Whether the module unload hook is installed
};

/**
 * @brief Returns the registry, created on first use and never destroyed
 *
 * Leaked on purpose so modules unloading during static destruction still find it.
 *
 * @return The registry
 */
static auto typeRegistry() -> Registry& {
	static Registry& r = *new Registry;
	return r;
}

}

using namespace _detail;

void registerType(const AssetTypeInfo& info) {
	auto& r = typeRegistry();
	std::unique_lock lock(r.mutex);

	// The unload hook is installed lazily by the first registration (the engine's core types), so
	// it exists before any extension can register. Priority 310 runs after AssetManager's eviction at
	// 300: assets of a module are freed while their type's function pointers still point at code.
	if (!r.hooked) {
		r.hooked = true;
		// must unload after assets at 300 and before node types
		toast::modules::onUnload("asset types", 310, [](toast::ModuleId id) {
			auto& reg = typeRegistry();
			std::unique_lock l(reg.mutex);
			std::erase_if(reg.types, [&](const auto& pair) { return pair.second.module == id; });
		});
	}

	const toast::ModuleId module = toast::currentModule();
	if (auto it = r.types.find(info.type); it != r.types.end() && it->second.module != module) {
		TOAST_WARN(
		    "Assets",
		    "Asset type '{}' is registered by two modules ({} and {}), the last one wins",
		    info.type,
		    it->second.module.value,
		    module.value
		);
	}
	r.types.insert_or_assign(std::string(info.type), Entry {info, module});
}

auto findType(std::string_view type) -> const AssetTypeInfo* {
	auto& r = typeRegistry();
	std::shared_lock lock(r.mutex);
	auto it = r.types.find(type);
	return it != r.types.end() ? &it->second.info : nullptr;
}

void forEachType(const std::function<void(const AssetTypeInfo&)>& fn) {
	std::vector<AssetTypeInfo> copy;
	{
		auto& r = typeRegistry();
		std::shared_lock lock(r.mutex);
		for (const auto& [_, entry] : r.types) {
			copy.push_back(entry.info);
		}
	}
	for (const auto& info : copy) {
		fn(info);
	}
}

namespace registry {

auto ownerOf(std::string_view type) -> toast::ModuleId {
	auto& r = typeRegistry();
	std::shared_lock lock(r.mutex);
	auto it = r.types.find(type);
	return it != r.types.end() ? it->second.module : toast::engine_module;
}

auto typesOf(toast::ModuleId module) -> std::vector<std::string> {
	auto& r = typeRegistry();
	std::shared_lock lock(r.mutex);
	std::vector<std::string> out;
	for (const auto& [name, entry] : r.types) {
		if (entry.module == module) {
			out.push_back(name);
		}
	}
	return out;
}

auto luaStubs() -> std::string {
	std::vector<std::string> names;
	forEachType([&](const AssetTypeInfo& info) {
		if (!info.lua_name.empty()) {
			names.emplace_back(info.lua_name);
		}
	});
	std::ranges::sort(names);

	std::string out = "-- generated from registered asset types\n";
	for (const auto& name : names) {
		// separate annotations keep the marker from replacing its class
		out += std::format("\n---@class {0} : Asset\n\n---@type TypeMarker<{0}>\n{0} = nil\n", name);
	}
	return out;
}

}

}

/**
 * @file uri_handler.cpp
 * @ingroup api_util
 */

#include "uri_handler.hpp"

#include <map>
#include <shared_mutex>
#include <toast/log.hpp>
#include <toast/module_registry.hpp>

namespace toast::uri {

namespace _detail {

/// One registered scheme, exactly one of root and resolver is set
struct Scheme {
	std::filesystem::path root;    ///< Folder, for folder schemes
	Resolver resolver;             ///< Function, for resolver schemes
	ModuleId module;               ///< Who registered it
};

/// One `core://name/` mount
struct Mount {
	std::filesystem::path folder;    ///< Mounted folder
	ModuleId module;                 ///< Who mounted it
};

/// All URI state
struct State {
	std::shared_mutex mutex;                                  ///< Readers share, registration is exclusive
	std::map<std::string, Scheme, std::less<>> schemes;       ///< By scheme name
	std::map<std::string, Mount, std::less<>> core_mounts;    ///< By mount name
	bool hooked = false;                                      ///< Whether the unload hook is installed
};

/**
 * @brief Returns the state, created on first use
 * @return The state
 */
static auto state() -> State& {
	// leaked on purpose other statics use it during unload
	static State& s = *new State;
	return s;
}

/**
 * @brief Installs the module unload hook (order 400) the first time something registers, caller holds the lock
 * @param s  The state
 */
static void hook(State& s) {
	if (s.hooked) {
		return;
	}
	s.hooked = true;
	modules::onUnload("uri schemes", 400, [](ModuleId id) {
		auto& st = state();
		std::unique_lock lock(st.mutex);
		std::erase_if(st.schemes, [&](const auto& pair) { return pair.second.module == id; });
		std::erase_if(st.core_mounts, [&](const auto& pair) { return pair.second.module == id; });
	});
}

/**
 * @brief Resolves the part after `core://`, caller holds the lock
 * @param s         The state
 * @param relative  Path after the scheme
 * @return The mount's folder plus the rest, else the core root plus all of it, else nullopt
 */
static auto resolveCore(State& s, std::string_view relative) -> std::optional<std::filesystem::path> {
	const auto slash = relative.find('/');
	if (slash != std::string_view::npos) {
		if (auto it = s.core_mounts.find(relative.substr(0, slash)); it != s.core_mounts.end()) {
			return it->second.folder / std::filesystem::path(relative.substr(slash + 1));
		}
	}
	if (auto it = s.schemes.find("core"); it != s.schemes.end() && !it->second.root.empty()) {
		return it->second.root / std::filesystem::path(relative);
	}
	return std::nullopt;
}

}

using namespace _detail;

auto split(std::string_view uri) noexcept -> std::optional<Parts> {
	const auto sep = uri.find("://");
	if (sep == std::string_view::npos || sep == 0) {
		return std::nullopt;
	}
	return Parts {uri.substr(0, sep), uri.substr(sep + 3)};
}

void registerScheme(std::string_view scheme, std::filesystem::path root) {
	auto& s = state();
	std::unique_lock lock(s.mutex);
	hook(s);
	s.schemes.insert_or_assign(std::string(scheme), Scheme {std::move(root), {}, currentModule()});
}

void registerScheme(std::string_view scheme, Resolver resolver) {
	auto& s = state();
	std::unique_lock lock(s.mutex);
	hook(s);
	s.schemes.insert_or_assign(std::string(scheme), Scheme {{}, std::move(resolver), currentModule()});
}

void unregisterScheme(std::string_view scheme) {
	auto& s = state();
	std::unique_lock lock(s.mutex);
	if (auto it = s.schemes.find(scheme); it != s.schemes.end()) {
		s.schemes.erase(it);
	}
}

auto hasScheme(std::string_view scheme) -> bool {
	auto& s = state();
	std::shared_lock lock(s.mutex);
	return s.schemes.contains(scheme);
}

auto root(std::string_view scheme) -> std::filesystem::path {
	auto& s = state();
	std::shared_lock lock(s.mutex);
	auto it = s.schemes.find(scheme);
	return it != s.schemes.end() ? it->second.root : std::filesystem::path {};
}

auto resolve(std::string_view uri) -> std::optional<std::filesystem::path> {
	const auto parts = split(uri);
	if (!parts) {
		return std::nullopt;
	}

	// Folder schemes resolve under the shared lock. For resolver schemes we
	// copy the function out and call it after releasing the lock, so a resolver that
	// itself resolves URIs (or registers schemes) can't deadlock.
	Resolver custom;
	{
		auto& s = state();
		std::shared_lock lock(s.mutex);
		if (parts->scheme == "core") {
			return resolveCore(s, parts->path);
		}
		auto it = s.schemes.find(parts->scheme);
		if (it == s.schemes.end()) {
			return std::nullopt;
		}
		if (!it->second.root.empty()) {
			return it->second.root / std::filesystem::path(parts->path);
		}
		custom = it->second.resolver;
	}
	return custom ? custom(parts->path) : std::nullopt;
}

auto fromPath(const std::filesystem::path& path) -> std::optional<std::string> {
	const auto target = path.lexically_normal();
	auto& s = state();
	std::shared_lock lock(s.mutex);

	// Try every folder scheme and core mount, keeping the match whose root
	// path is longest. Mounts usually sit inside another scheme's folder (an
	// extension's assets inside the project), and the deeper one is what we
	// want. A root contains the path when the relative path doesn't climb
	// out with "..". The first element is compared as a path, so it works with
	// both the wide (Windows) and narrow native strings.
	std::optional<std::string> best;
	usize best_len = 0;
	auto consider = [&](std::string_view prefix, const std::filesystem::path& root) {
		const auto rel = target.lexically_relative(root.lexically_normal());
		if (rel.empty() || *rel.begin() == ".." || rel.is_absolute()) {
			return;
		}
		const usize len = root.native().size();
		if (len > best_len) {
			best_len = len;
			best = std::string(prefix) + rel.generic_string();
		}
	};

	for (const auto& [name, scheme] : s.schemes) {
		if (!scheme.root.empty()) {
			consider(name + "://", scheme.root);
		}
	}
	for (const auto& [name, mount] : s.core_mounts) {
		consider("core://" + name + "/", mount.folder);
	}
	return best;
}

void mountCore(std::string_view name, std::filesystem::path folder) {
	auto& s = state();
	std::unique_lock lock(s.mutex);
	hook(s);
	if (s.core_mounts.contains(name)) {
		TOAST_WARN("URI", "core://{}/ was already mounted, the new folder replaces it", name);
	}
	s.core_mounts.insert_or_assign(std::string(name), Mount {std::move(folder), currentModule()});
}

auto coreMounts() -> std::vector<std::pair<std::string, std::filesystem::path>> {
	auto& s = state();
	std::shared_lock lock(s.mutex);
	std::vector<std::pair<std::string, std::filesystem::path>> out;
	out.reserve(s.core_mounts.size());
	for (const auto& [name, mount] : s.core_mounts) {
		out.emplace_back(name, mount.folder);
	}
	return out;
}

}

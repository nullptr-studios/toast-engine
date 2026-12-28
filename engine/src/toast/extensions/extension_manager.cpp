/**
 * @file extension_manager.cpp
 *
 * Folder layout under the cache, per extension id:
 *
 * - `extensions/<id>/src`: the git checkout (not used for local folders or overrides)
 * - `extensions/<id>/out`: `xmake install` output: `bin/`, `lib/`, `include/`, `assets/`, the manifest, `reflect.json`,
 * `dependencies.json`
 * - `extensions/<id>/.loaded/<pid>-<n>`: shadow copies of `out/bin` that are actually loaded. The process id keeps the
 * editor and a player running the same project apart
 * - `extensions/.fetch/<hash>`: staging for a clone before its id is known
 *
 * @ingroup api_extensions
 */

#include "extension_manager.hpp"

#include "../assets/asset_manager.hpp"
#include "../assets/pack.hpp"
#include "extension_events.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <nlohmann/json.hpp>
#include <ranges>
#include <set>
#include <sstream>
#include <toast/events/event_internal.hpp>
#include <toast/log.hpp>
#include <toast/module_registry.hpp>
#include <toast/run_mode.hpp>
#include <toast/settings/registry.hpp>
#include <toast/uri_handler.hpp>

#ifdef _WIN32
#include <windows.h>
#else
#include <csignal>
#include <unistd.h>
#endif

namespace toast::extensions {

namespace _detail {

/**
 * @brief Returns the id of this process, which names its shadow copies
 * @return The id
 */
static auto processId() -> u32 {
#ifdef _WIN32
	return GetCurrentProcessId();
#else
	return static_cast<u32>(getpid());
#endif
}

/**
 * @brief Tells whether a process is still running
 * @param id  Process id
 * @return False once it's gone
 */
static auto processRunning(u32 id) -> bool {
#ifdef _WIN32
	HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, id);
	if (process == nullptr) {
		// it exists but belongs to someone else
		return GetLastError() == ERROR_ACCESS_DENIED;
	}
	const bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
	CloseHandle(process);
	return running;
#else
	return kill(static_cast<pid_t>(id), 0) == 0 || errno == EPERM;
#endif
}

/**
 * @brief Deletes the shadow copies left by processes that are gone
 * @param extensions The cache's `extensions` folder
 */
static void removeOldShadows(const std::filesystem::path& extensions) {
	std::error_code ec;
	std::vector<std::filesystem::path> old;
	for (const auto& extension : std::filesystem::directory_iterator(extensions, ec)) {
		std::error_code inner;
		for (const auto& shadow : std::filesystem::directory_iterator(extension.path() / ".loaded", inner)) {
			// names without a dash come from versions that didn't write the process id
			const std::string name = shadow.path().filename().string();
			const auto dash = name.find('-');
			u32 id = 0;
			if (dash != std::string::npos) {
				std::from_chars(name.data(), name.data() + dash, id);
			}
			if (id == 0 || !processRunning(id)) {
				old.push_back(shadow.path());
			}
		}
	}
	for (const auto& path : old) {
		std::filesystem::remove_all(path, ec);
	}
}

}

using namespace _detail;

/// Everything the manager knows about one extension, from where it comes from to its live instance
struct ExtensionManager::Entry {
	ExtensionManifest manifest;               ///< Parsed manifest, re-read after checkouts and before each activation
	std::string url;                          ///< Url as requested, or `local:`, `host:`, `installed:` pseudo-urls
	std::string version = "latest";           ///< Requested version
	bool required_by_project = false;         ///< Listed by the project or a host folder, not just a transitive dependency
	bool overridden = false;                  ///< Source is a local folder (dependency path or override), not a managed checkout
	bool installed = false;                   ///< Prebuilt in a shipped game: the library sits directly in `install`, no `bin/`
	std::filesystem::path source;             ///< Source folder
	std::filesystem::path install;            ///< Install folder
	std::vector<std::string> dependencies;    ///< Dependency ids, resolved from the manifest's urls and folders

	ModuleId module;                          ///< Module allocated on activation
	Library library;                          ///< Loaded shadow copy; empty for editor-only extensions
	const ExtensionEntry* entry = nullptr;    ///< Points into `library`
	Extension* instance = nullptr;            ///< Created by `entry->create`, or `editor_only_instance`
	std::unique_ptr<Extension> editor_only_instance;    ///< Do-nothing Extension for editor-only extensions
	std::unique_ptr<ExtensionContext> context;          ///< Passed to every hook
	bool active = false;                                ///< Library loaded and init() ran
	bool loaded = false;                                ///< load() ran and unload() hasn't
	std::string error;                                  ///< Last failure, shown in the editor
	bool in_cycle = false;                              ///< Part of a dependency cycle; order() sets it and activate() refuses it

	/// @return The library's base name: the id with `.` and `-` replaced by `_`, matching the xmake rule
	[[nodiscard]]
	auto libraryName() const -> std::string {
		std::string name = manifest.id;
		std::ranges::replace_if(name, [](char c) { return c == '.' || c == '-'; }, '_');
		return name;
	}
};

namespace _detail {

/// Shorthand for the progress stages
using Stage = event::ExtensionReloadProgress::Stage;

/**
 * @brief Reads a JSON file
 * @param file Path
 * @return The parsed value, or an empty object if the file is missing or invalid
 */
static auto readJson(const std::filesystem::path& file) -> nlohmann::json {
	std::ifstream in(file, std::ios::binary);
	if (!in) {
		return nlohmann::json::object();
	}
	try {
		return nlohmann::json::parse(in);
	} catch (const std::exception&) { return nlohmann::json::object(); }
}

/**
 * @brief Writes JSON pretty-printed with 2 spaces, creating the folder, errors are ignored
 * @param file Path
 * @param json Value
 */
static void writeJson(const std::filesystem::path& file, const nlohmann::json& json) {
	std::error_code ec;
	std::filesystem::create_directories(file.parent_path(), ec);
	std::ofstream out(file, std::ios::binary | std::ios::trunc);
	out << json.dump(2) << "\n";
}

/**
 * @brief Last path segment of a normalized url, e.g. `toast-fmod`
 *
 * Used to match a url dependency to a local folder of the same name, so a
 * sibling checkout you're working on wins over a second clone.
 *
 * @param normalized Output of normalizeUrl()
 * @return The repository name
 */
static auto repoName(std::string_view normalized) -> std::string_view {
	const auto slash = normalized.rfind('/');
	return slash == std::string_view::npos ? normalized : normalized.substr(slash + 1);
}

/**
 * @brief Runs an extension hook inside its ModuleScope and turns exceptions into log errors
 * @tparam Fn       Callable
 * @param manifest  For the error message
 * @param module    Module to attribute registrations to
 * @param what      Hook name for the error message
 * @param fn        The call
 */
template<typename Fn>
static void guarded(const ExtensionManifest& manifest, ModuleId module, std::string_view what, Fn&& fn) {
	ModuleScope scope(module);
	try {
		fn();
	} catch (const std::exception& e) {
		TOAST_ERROR("Extensions", "{} threw in {}: {}", manifest.name, what, e.what());
	} catch (...) { TOAST_ERROR("Extensions", "{} threw in {}", manifest.name, what); }
}

}

using namespace _detail;

auto hostFolders() -> std::vector<std::filesystem::path>& {
	static std::vector<std::filesystem::path> folders;
	return folders;
}

void addHostFolder(const std::filesystem::path& folder) {
	auto& folders = hostFolders();
	if (std::ranges::find(folders, folder) == folders.end()) {
		folders.push_back(folder);
	}
}

ExtensionManager::ExtensionManager(Paths paths) : m_paths(std::move(paths)) {
	// caches written before the plugins -> extensions rename keep their checkouts and lock state
	for (auto [from, to] : std::initializer_list<std::pair<const char*, const char*>> {
	       {               "plugins",                "extensions"},
	       {     "plugins_lock.json",      "extensions_lock.json"},
	       {"plugins_overrides.json", "extensions_overrides.json"},
	       { "plugins_disabled.json",  "extensions_disabled.json"},
	}) {
		std::error_code ec;
		if (std::filesystem::exists(m_paths.cache / from, ec) && not std::filesystem::exists(m_paths.cache / to, ec)) {
			std::filesystem::rename(m_paths.cache / from, m_paths.cache / to, ec);
			if (ec) {
				TOAST_WARN("Extensions", "Couldn't move {} to {}: {}", from, to, ec.message());
			}
		}
	}

	removeOldShadows(m_paths.cache / "extensions");
	m_lock = readLock(m_paths.cache / "extensions_lock.json");
	m_overrides = readOverrides(m_paths.cache / "extensions_overrides.json");
	m_disabled = readDisabled(m_paths.cache / "extensions_disabled.json");
}

ExtensionManager::~ExtensionManager() {
	deactivateAll();
}

auto ExtensionManager::entryFor(const std::string& id) -> Entry* {
	auto it = std::ranges::find_if(m_entries, [&](const auto& e) { return e->manifest.id == id; });
	return it != m_entries.end() ? it->get() : nullptr;
}

auto ExtensionManager::fetch(const std::string& url) -> std::optional<std::filesystem::path> {
	const auto staging =
	    m_paths.cache / "extensions" / ".fetch" / std::format("{:016x}", std::hash<std::string> {}(normalizeUrl(url)));
	std::error_code ec;
	std::filesystem::remove_all(staging, ec);
	if (!git::clone(url, staging)) {
		TOAST_ERROR("Extensions", "Could not clone {}", url);
		return std::nullopt;
	}
	const auto manifest = readManifest(staging);
	if (!manifest) {
		TOAST_ERROR("Extensions", "{} has no valid manifest (a .toast file with an `id`) at its root", url);
		return std::nullopt;
	}
	auto dest = m_paths.cache / "extensions" / manifest->id / "src";
	std::filesystem::remove_all(dest, ec);
	std::filesystem::create_directories(dest.parent_path(), ec);
	std::filesystem::rename(staging, dest, ec);
	if (ec) {
		TOAST_ERROR("Extensions", "Could not move {} into {}: {}", url, dest.string(), ec.message());
		return std::nullopt;
	}
	m_lock[manifest->id].url = url;
	return dest;
}

auto ExtensionManager::checkoutVersion(Entry& e) -> bool {
	if (e.overridden) {
		return true;
	}
	// fast path: the lock already picked a commit for this exact request. Stay on it (reproducible
	// builds across machines and restarts); fetch only if the clone doesn't have it yet
	auto& lock = m_lock[e.manifest.id];
	const bool same_request = lock.version == e.version && !lock.commit.empty();
	if (same_request) {
		if (git::head(e.source) != lock.commit && !git::checkout(e.source, lock.commit)) {
			git::fetch(e.source);
			if (!git::checkout(e.source, lock.commit)) {
				e.error = std::format("cannot check out locked commit {}", lock.commit);
				return false;
			}
		}
		return true;
	}

	// new or changed request: resolve it to a commit. `latest` = highest tag, else the remote's default
	// branch, else whatever is checked out. A tag resolves as itself. Anything else is tried as a remote
	// branch first (so we follow upstream, not a stale local branch) and then as a raw ref or commit
	std::optional<std::string> target;
	if (e.version == "latest") {
		if (auto tag = git::latestTag(e.source)) {
			target = git::resolve(e.source, *tag);
		} else {
			target = git::resolve(e.source, "origin/HEAD");
			if (!target) {
				target = git::head(e.source);
			}
		}
	} else if (git::isTag(e.source, e.version)) {
		target = git::resolve(e.source, e.version);
	} else {
		target = git::resolve(e.source, "origin/" + e.version);
		if (!target) {
			target = git::resolve(e.source, e.version);
		}
	}
	if (!target) {
		e.error = std::format("version '{}' does not exist", e.version);
		return false;
	}
	if (!git::checkout(e.source, *target)) {
		e.error = std::format("cannot check out {}", *target);
		return false;
	}
	lock.version = e.version;
	lock.commit = *target;
	lock.url = e.url;
	return true;
}

auto ExtensionManager::resolve(bool network) -> bool {
	ZoneScoped;
	m_requirements = m_paths.project_file.empty() ? std::vector<Requirement> {} : readRequirements(m_paths.project_file);

	// forget everything not loaded right now; active entries are kept so a resolve during a session
	// (after add/remove) doesn't disturb extensions that are running
	std::erase_if(m_entries, [](const auto& e) { return !e->active; });

	/// One url or folder waiting to be resolved
	struct Pending {
		std::string url;        ///< Url or pseudo-url
		std::string version;    ///< Requested version
		bool required;          ///< Came from the project or a host folder, not from another manifest
		std::string path;       ///< Folder, when it's not a url
	};

	// seed the work list with the project's dependencies and the host's folders. These are the
	// "required" roots; anything found while walking their manifests is a transitive dependency
	std::vector<Pending> work;
	work.reserve(m_requirements.size());
	for (const auto& r : m_requirements) {
		work.push_back({r.url, r.version, true, r.path});
	}
	for (const auto& folder : hostFolders()) {
		work.push_back({"host:" + folder.generic_string(), "latest", true, folder.string()});
	}

	// shipped game: no git, no xmake. The packer wrote each extension's manifest into configs.pak and
	// its dependency ids into the pack index, and the libraries sit prebuilt in <project>/extensions
	if (const auto shipped = assets::AssetManager::shippedExtensions(); !shipped.empty()) {
		const auto folder = assets::AssetManager::projectRoot() / "extensions";
		std::optional<assets::PackArchive> configs;
		try {
			configs.emplace(assets::AssetManager::projectRoot() / "configs.pak");
		} catch (const std::exception& error) {
			TOAST_ERROR("Extensions", "configs.pak holds the extension manifests and cannot be read: {}", error.what());
			return false;
		}
		for (const auto& item : shipped) {
			const auto name = "extensions/" + item.id + ".toast";
			const auto bytes = configs->read(name);
			auto manifest =
			    bytes ? readManifestText({reinterpret_cast<const char*>(bytes->data()), bytes->size()}, folder, name) : std::nullopt;
			if (!manifest) {
				TOAST_ERROR("Extensions", "The manifest of {} is missing from configs.pak", item.id);
				continue;
			}
			if (entryFor(manifest->id) != nullptr) {
				continue;
			}
			auto entry = std::make_unique<Entry>();
			entry->manifest = *manifest;
			entry->url = "installed:" + manifest->id;
			entry->required_by_project = true;
			entry->installed = true;
			entry->source = folder;
			entry->install = folder;
			if (const auto deps = nlohmann::json::parse(item.dependencies, nullptr, false); deps.is_array()) {
				for (const auto& dep : deps) {
					entry->dependencies.push_back(dep.get<std::string>());
				}
			}
			m_entries.push_back(std::move(entry));
		}
		order();
		TOAST_INFO("Extensions", "{} installed extension(s)", m_entries.size());
		return !m_entries.empty();
	}

	// breadth-first walk over the dependency graph, deduplicated by normalized url. For each item:
	//   1. skip a url whose repo name matches a local folder already in use (local checkouts win)
	//   2. map url -> id through the lock, then id -> source folder (override, or extensions/<id>/src)
	//   3. clone if there's no manifest there yet (only with network)
	//   4. read the manifest; an override registered for that id replaces the source
	//   5. check out the right commit, re-read the manifest, queue its dependencies
	// Errors mark the result as failed but the walk carries on, so one bad url doesn't block the rest
	std::set<std::string> seen;
	bool ok = true;
	while (!work.empty()) {
		const Pending next = work.front();
		work.erase(work.begin());
		const auto key = normalizeUrl(next.url);
		if (next.path.empty()) {
			const bool local = std::ranges::any_of(m_entries, [&](const auto& e) {
				return e->overridden && e->source.filename().string() == repoName(key);
			});
			if (local) {
				seen.insert(key);
				continue;
			}
		}
		if (!seen.insert(key).second) {
			if (next.required) {
				for (auto& e : m_entries) {
					if (normalizeUrl(e->url) == key) {
						e->required_by_project = true;
					}
				}
			}
			continue;
		}

		// the lock remembers which id a url is
		std::string id;
		for (const auto& [lock_id, lock] : m_lock) {
			if (normalizeUrl(lock.url) == key) {
				id = lock_id;
			}
		}

		std::filesystem::path source;
		bool overridden = false;
		if (!next.path.empty()) {
			source = m_paths.project_file.parent_path() / next.path;
			overridden = true;
		} else if (!id.empty()) {
			if (auto it = m_overrides.find(id); it != m_overrides.end()) {
				source = it->second;
				overridden = true;
			} else {
				source = m_paths.cache / "extensions" / id / "src";
			}
		}
		if (source.empty() || !findManifest(source)) {
			if (!next.path.empty()) {
				TOAST_ERROR("Extensions", "{} has no manifest (a .toast file with an `id`)", source.string());
				ok = false;
				continue;
			}
			if (!network) {
				TOAST_ERROR("Extensions", "{} is not downloaded yet", next.url);
				ok = false;
				continue;
			}
			auto fetched = fetch(next.url);
			if (!fetched) {
				ok = false;
				continue;
			}
			source = *fetched;
		}

		auto manifest = readManifest(source);
		if (!manifest) {
			ok = false;
			continue;
		}
		if (auto it = m_overrides.find(manifest->id); it != m_overrides.end() && !overridden) {
			source = it->second;
			overridden = true;
			if (auto local = readManifest(source)) {
				manifest = local;
			}
		}

		if (Entry* existing = entryFor(manifest->id)) {
			existing->required_by_project = existing->required_by_project || next.required;
			continue;    // still active from before
		}

		auto entry = std::make_unique<Entry>();
		entry->manifest = *manifest;
		entry->url = next.url;
		entry->version = next.version;
		entry->required_by_project = next.required;
		entry->overridden = overridden;
		entry->source = source;
		entry->install = m_paths.cache / "extensions" / manifest->id / "out";
		m_lock[manifest->id].url = next.url;

		if (!checkoutVersion(*entry)) {
			TOAST_ERROR("Extensions", "{}: {}", entry->manifest.name, entry->error);
			ok = false;
		}
		// the checkout may have changed the manifest
		if (auto updated = readManifest(entry->source)) {
			entry->manifest = *updated;
		}

		for (const auto& dep : entry->manifest.dependencies) {
			const auto r = parseDependency(dep, entry->source);
			work.push_back({r.url, r.version, false, r.path});
		}
		m_entries.push_back(std::move(entry));
	}

	// second pass: turn each manifest's dependency urls/folders into ids now that every entry is
	// known. A url also matches a local folder with the same repo name, mirroring step 1 above
	for (auto& e : m_entries) {
		e->dependencies.clear();
		for (const auto& dep : e->manifest.dependencies) {
			const auto key = normalizeUrl(parseDependency(dep, e->source).url);
			for (const auto& other : m_entries) {
				const bool same_url = normalizeUrl(other->url) == key;
				const bool same_folder = other->overridden && other->source.filename().string() == repoName(key);
				if (same_url || same_folder) {
					e->dependencies.push_back(other->manifest.id);
				}
			}
		}
	}

	order();
	saveLock();
	TOAST_INFO("Extensions", "{} extension(s) in the project", m_entries.size());
	return ok;
}

void ExtensionManager::order() {
	// load dependencies first so linked libraries resolve. `place` is a post-order DFS that emits an
	// entry after all of its dependencies. Roots are taken in (order desc, id asc), so among independent
	// extensions the higher [Config] order loads first, and ties are stable by id.
	//
	// Extensions can't depend on each other in a loop. `path` is the chain being placed right now; when
	// a dependency is already on it, everything from that point on is a cycle. Those entries get
	// `in_cycle` and an error, and activate() refuses them, so the cycle (and anything that needs it)
	// stays switched off until a manifest is fixed. They still go into the sequence so they show in the
	// editor's list.
	//
	// `[Config] after_dependencies` pushes an extension as late as the graph allows. Roots are placed in
	// two passes: first every extension that doesn't need a late one, then the late ones and whatever
	// needs them. A late extension still loads before anything that depends on it (it has to, for linking),
	// but after everything else. A first-pass root never pulls a late entry forward, because needing one
	// would have made it late too
	std::vector<std::unique_ptr<Entry>> sorted;

	std::vector<Entry*> by_order;
	by_order.reserve(m_entries.size());
	for (auto& e : m_entries) {
		e->in_cycle = false;
		by_order.push_back(e.get());
	}
	std::ranges::stable_sort(by_order, [](const Entry* a, const Entry* b) {
		if (a->manifest.order != b->manifest.order) {
			return a->manifest.order > b->manifest.order;
		}
		return a->manifest.id < b->manifest.id;
	});

	// late = flagged, or needs (directly or not) something flagged. `visiting` breaks cycles; the cycle
	// itself is reported by `place`
	std::map<std::string, bool> late;
	std::set<std::string> visiting;
	std::function<bool(Entry*)> is_late = [&](Entry* e) -> bool {
		if (const auto it = late.find(e->manifest.id); it != late.end()) {
			return it->second;
		}
		if (!visiting.insert(e->manifest.id).second) {
			return false;
		}
		bool result = e->manifest.after_dependencies;
		for (const auto& dep : e->dependencies) {
			if (Entry* d = entryFor(dep); d != nullptr && is_late(d)) {
				result = true;
			}
		}
		visiting.erase(e->manifest.id);
		late[e->manifest.id] = result;
		return result;
	};

	std::vector<std::string> sequence;
	std::set<std::string> done;
	std::vector<Entry*> path;
	std::function<void(Entry*)> place = [&](Entry* e) {
		if (done.contains(e->manifest.id)) {
			return;
		}
		if (const auto on_path = std::ranges::find(path, e); on_path != path.end()) {
			std::string chain;
			for (auto it = on_path; it != path.end(); ++it) {
				chain += (*it)->manifest.name + " -> ";
			}
			chain += e->manifest.name;
			for (auto it = on_path; it != path.end(); ++it) {
				(*it)->in_cycle = true;
				(*it)->error = std::format("dependency cycle: {}", chain);
			}
			TOAST_ERROR("Extensions", "Dependency cycle: {}. Extensions can't depend on each other, remove one of the links", chain);
			return;
		}
		path.push_back(e);
		for (const auto& dep : e->dependencies) {
			if (Entry* d = entryFor(dep)) {
				place(d);
			}
		}
		path.pop_back();
		done.insert(e->manifest.id);
		sequence.push_back(e->manifest.id);
	};
	for (const bool late_pass : {false, true}) {
		for (Entry* e : by_order) {
			if (is_late(e) == late_pass) {
				place(e);
			}
		}
	}

	// move the unique_ptrs over in sequence order; moved-from slots are null, hence the `e &&`
	for (const auto& id : sequence) {
		auto it = std::ranges::find_if(m_entries, [&](const auto& e) { return e && e->manifest.id == id; });
		sorted.push_back(std::move(*it));
	}
	m_entries = std::move(sorted);
}

auto ExtensionManager::needsBuild(const Entry& e) const -> bool {
	if (e.installed || e.manifest.editor_only) {
		return false;
	}
	const auto lib = e.install / "bin" / libraryFileName(e.libraryName());
	if (!std::filesystem::exists(lib)) {
		return true;
	}
	if (e.overridden) {
		return true;
	}
	if (engineChanged(e)) {
		return true;
	}
	const auto it = m_lock.find(e.manifest.id);
	return it == m_lock.end() || it->second.built_commit != it->second.commit;
}

auto ExtensionManager::engineChanged(const Entry& e) const -> bool {
	std::ifstream in(e.install / "engine_stamp.txt", std::ios::binary);
	if (!in) {
		return true;
	}
	const std::string built {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
	return built != engineStamp(m_paths.sdk);
}

auto ExtensionManager::missingDependency(const Entry& e) const -> const Entry* {
	if (e.manifest.editor_only) {
		return nullptr;
	}
	const auto lib_file =
	    e.installed ? e.install / libraryFileName(e.libraryName()) : e.install / "bin" / libraryFileName(e.libraryName());
	// an inactive dependency only blocks us if our library imports its DLL; a dependency used purely
	// through services or headers can be missing and we still load. When imports can't be read
	// (non-Windows, or an unreadable file) every inactive dependency blocks
	const auto linked = linkedLibraries(lib_file);
	for (const auto& dep : e.dependencies) {
		const auto it = std::ranges::find_if(m_entries, [&](const auto& other) { return other->manifest.id == dep; });
		const Entry* d = it != m_entries.end() ? it->get() : nullptr;
		if (d == nullptr || d->active) {
			continue;
		}
		if (linked) {
			auto file = libraryFileName(d->libraryName());
			std::ranges::transform(file, file.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (std::ranges::find(*linked, file) == linked->end()) {
				continue;
			}
		}
		return d;
	}
	return nullptr;
}

auto ExtensionManager::buildOne(Entry& e, f32 base, f32 span) -> bool {
	// a cycle can't build: xmake stops on it too, and order() already said why
	if (e.in_cycle) {
		return false;
	}
	if (e.manifest.editor_only) {
		return true;
	}
	progress(e.manifest.id, static_cast<i32>(Stage::build), base, std::format("Building {}", e.manifest.name));

	// headers include dependency headers so add transitive installs
	std::string deps;
	std::set<std::string> seen {e.manifest.id};
	std::function<void(const Entry&)> collect = [&](const Entry& from) {
		for (const auto& dep : from.dependencies) {
			if (!seen.insert(dep).second) {
				continue;
			}
			if (const Entry* d = entryFor(dep)) {
				collect(*d);    // its own dependencies first
				deps += (deps.empty() ? "" : ";") + d->install.string();
			}
		}
	};
	collect(e);

	// xmake prints "[ 42%]: ..." lines; those move the bar inside our slice of it. Every other line is
	// forwarded at the last known fraction so the editor can show it as the current task
	f32 last_fraction = base;
	BuildRequest request {
	  .source = e.source,
	  .install = e.install,
	  .sdk = m_paths.sdk,
	  .dependencies = deps,
	  .project_bin = m_paths.bin,
	  .mode = engineBuildMode(),
	  .rebuild = engineChanged(e),
	  .on_line = [&](std::string_view line) {
		  if (line.size() > 6 && line[0] == '[' && line[4] == '%') {
			  const f32 percent = static_cast<f32>(std::atoi(std::string(line.substr(1, 3)).c_str())) / 100.0F;
			  last_fraction = base + (span * percent);
			  progress(e.manifest.id, static_cast<i32>(Stage::build), last_fraction, std::string(line));
		  } else if (!line.empty()) {
			  // every other line of the build is the detail of the task the host shows
			  progress(e.manifest.id, static_cast<i32>(Stage::build), last_fraction, std::string(line));
		  }
	  },
	};
	if (!build(request)) {
		e.error = "build failed, see the log";
		progress(e.manifest.id, static_cast<i32>(Stage::failed), base + span, std::format("{} failed to build", e.manifest.name));
		return false;
	}
	// remember what was built so needsBuild() can skip it next time, and leave the dependency ids next
	// to the install for the packer
	if (!e.overridden) {
		m_lock[e.manifest.id].built_commit = m_lock[e.manifest.id].commit;
	}
	std::ofstream(e.install / "engine_stamp.txt", std::ios::binary | std::ios::trunc) << engineStamp(m_paths.sdk);
	writeJson(
	    e.install / "dependencies.json",
	    nlohmann::json {
	      {"ids", e.dependencies}
	}
	);
	e.error.clear();
	saveLock();
	return true;
}

auto ExtensionManager::buildAll() -> bool {
	ZoneScoped;
	std::vector<Entry*> todo;
	for (auto& e : m_entries) {
		if (!e->active && !e->in_cycle && needsBuild(*e)) {
			todo.push_back(e.get());
		}
	}
	for (Entry* e : todo) {
		if (!e->manifest.editor_only) {
			progress(e->manifest.id, static_cast<i32>(Stage::queued), 0.0F, e->manifest.name);
		}
	}
	progress("", static_cast<i32>(Stage::queued), 0.0F, "");
	bool ok = true;
	for (usize i = 0; i < todo.size(); ++i) {
		const f32 span = 1.0F / static_cast<f32>(todo.size());
		ok = buildOne(*todo[i], span * static_cast<f32>(i), span) && ok;
	}
	if (!todo.empty()) {
		progress(
		    "", static_cast<i32>(ok ? Stage::done : Stage::failed), 1.0F, ok ? "Extensions built" : "Some extensions failed to build"
		);
	}
	return ok;
}

auto ExtensionManager::plan() const -> std::vector<PlannedBuild> {
	ZoneScoped;
	std::vector<PlannedBuild> out;
	if (m_paths.project_file.empty()) {
		return out;
	}

	struct Pending {
		std::string url;
		std::string path;
	};

	std::vector<Pending> work;
	for (const auto& r : readRequirements(m_paths.project_file)) {
		work.push_back({r.url, r.path});
	}
	for (const auto& folder : hostFolders()) {
		work.push_back({"host:" + folder.generic_string(), folder.string()});
	}

	// same walk as resolve() but read-only: no clone, no checkout, no lock writes. A url with no
	// checkout yet is reported by its repo name since we can't know its id without cloning
	std::set<std::string> seen_urls;
	std::set<std::string> seen_ids;
	std::vector<std::string> local_folders;
	while (!work.empty()) {
		const Pending next = work.front();
		work.erase(work.begin());
		const auto key = normalizeUrl(next.url);
		if (next.path.empty() && std::ranges::find(local_folders, std::string(repoName(key))) != local_folders.end()) {
			continue;
		}
		if (!seen_urls.insert(key).second) {
			continue;
		}

		std::string id;
		for (const auto& [lock_id, lock] : m_lock) {
			if (normalizeUrl(lock.url) == key) {
				id = lock_id;
			}
		}

		std::filesystem::path source;
		bool overridden = false;
		if (!next.path.empty()) {
			source = m_paths.project_file.parent_path() / next.path;
			overridden = true;
		} else if (!id.empty()) {
			if (auto it = m_overrides.find(id); it != m_overrides.end()) {
				source = it->second;
				overridden = true;
			} else {
				source = m_paths.cache / "extensions" / id / "src";
			}
		}
		if (source.empty() || !findManifest(source)) {
			if (next.path.empty()) {
				out.push_back({key, std::string(repoName(key))});
			}
			continue;
		}

		auto manifest = readManifest(source);
		if (!manifest) {
			continue;
		}
		if (auto it = m_overrides.find(manifest->id); it != m_overrides.end() && !overridden) {
			overridden = true;
			if (auto local = readManifest(it->second)) {
				manifest = local;
			}
		}
		if (!seen_ids.insert(manifest->id).second) {
			continue;
		}
		if (overridden) {
			local_folders.push_back(source.filename().string());
		}

		Entry probe;
		probe.manifest = *manifest;
		probe.overridden = overridden;
		probe.install = m_paths.cache / "extensions" / manifest->id / "out";
		if (needsBuild(probe)) {
			out.push_back({manifest->id, manifest->name});
		}

		for (const auto& dep : manifest->dependencies) {
			const auto r = parseDependency(dep, source);
			work.push_back({r.url, r.path});
		}
	}
	return out;
}

auto ExtensionManager::activate(Entry& e) -> bool {
	ZoneScoped;
	if (m_disabled.contains(e.manifest.id)) {
		return false;
	}
	// order() set the error already
	if (e.in_cycle) {
		return false;
	}
	// editor-only extensions get a module and a do-nothing Extension, but no library. Outside the
	// editor they simply don't load
	if (e.manifest.editor_only) {
		if (runMode() != RunMode::editor) {
			return false;
		}
		e.module = modules::allocate();
		modules::setNamespace(e.module, e.manifest.ns);
		e.editor_only_instance = std::make_unique<Extension>();
		e.instance = e.editor_only_instance.get();
		e.context = std::make_unique<ExtensionContext>(e.manifest, e.module, e.install / "assets");
		e.active = true;
		e.error.clear();
		TOAST_INFO("Extensions", "{} {} is active (editor tools)", e.manifest.name, e.manifest.versionString());
		return true;
	}
	const auto lib_file =
	    e.installed ? e.install / libraryFileName(e.libraryName()) : e.install / "bin" / libraryFileName(e.libraryName());
	if (!std::filesystem::exists(lib_file)) {
		// the card shows this under the name; a full path first is one long word that the card cuts off
		e.error = std::format("{} was not built, see the log", lib_file.filename().string());
		TOAST_ERROR("Extensions", "{}: {} was not built", e.manifest.name, lib_file.string());
		return false;
	}

	e.module = modules::allocate();
	modules::setNamespace(e.module, e.manifest.ns);

	// load a shadow copy under our module, so static constructors that run during the load (settings
	// groups, TOAST_PROTO_EVENT, service registrations) are attributed to this extension
	std::optional<Library> lib;
	{
		ModuleScope scope(e.module);
		const std::string shadow = std::format("{}-{}", processId(), ++m_load_counter);
		lib = Library::load(lib_file, m_paths.cache / "extensions" / e.manifest.id / ".loaded" / shadow);
	}
	if (!lib) {
		e.error = "the library could not be loaded";
		return false;
	}
	// check the entry point and ABI before calling anything else in the library. Returning here drops
	// `lib`, which unloads it again. The module id allocated above isn't released on these paths
	const ExtensionEntry* entry = lib->entry();
	if (entry == nullptr) {
		e.error = "the library has no toast_extension_entry (TOAST_EXTENSION missing)";
		TOAST_ERROR("Extensions", "{}: {}", e.manifest.name, e.error);
		return false;
	}
	if (entry->abi_version != extension_abi_version || std::string_view(entry->abi_tag) != engineAbiTag()) {
		e.error = std::format(
		    "built for abi {} ({}), the engine is abi {} ({}); rebuild it",
		    entry->abi_version,
		    entry->abi_tag,
		    extension_abi_version,
		    engineAbiTag()
		);
		TOAST_ERROR("Extensions", "{}: {}", e.manifest.name, e.error);
		return false;
	}

	e.library = std::move(*lib);
	e.entry = entry;
	const auto assets = e.install / "assets";
	e.context = std::make_unique<ExtensionContext>(e.manifest, e.module, assets);

	// types first (so init() can create nodes), then the core:// mount and an asset manifest refresh
	// (so init() can load its own assets), then the instance and init(). Settings files are reapplied
	// after init so groups created there get their saved values
	{
		ModuleScope scope(e.module);
		entry->register_types();
		if (std::filesystem::exists(assets)) {
			uri::mountCore(e.manifest.name, assets);
			if (assets::AssetManager::isInitialized()) {
				assets::AssetManager::get().reloadManifest();
			}
		}
		e.instance = entry->create();
	}
	guarded(e.manifest, e.module, "init", [&] { e.instance->init(*e.context); });
	params::Registry::get().loadFreshGroups();
	e.active = true;
	e.error.clear();
	writeReflection(e);
	TOAST_INFO("Extensions", "{} {} is active", e.manifest.name, e.manifest.versionString());
	return true;
}

void ExtensionManager::beforeReload(const std::vector<std::string>& affected) {
	for (auto& e : m_entries) {
		if (e->active && e->loaded && e->instance != nullptr) {
			guarded(e->manifest, e->module, "beforeReload", [&] { e->instance->beforeReload(*e->context); });
		}
	}
	if (on_before_reload) {
		on_before_reload(affected);
	}
}

void ExtensionManager::afterReload(const std::vector<std::string>& affected) {
	if (on_after_reload) {
		on_after_reload(affected);
	}
	for (auto& e : m_entries) {
		if (e->active && e->loaded && e->instance != nullptr) {
			guarded(e->manifest, e->module, "afterReload", [&] { e->instance->afterReload(*e->context); });
		}
	}
}

void ExtensionManager::deactivate(Entry& e) {
	if (!e.active) {
		return;
	}
	// teardown order matters, every step still needs the library's code:
	//   1. unload() and destroy() hooks
	//   2. drain queued events, some may be types or callbacks from this library
	//   3. modules::unload runs every onUnload hook (layers, services, proto events, types, ...).
	//      This comes before the instance is deleted: a service or layer registered as a pointer
	//      into the extension object (or its members) must be gone before that object is.
	//   4. delete the instance with the library's own delete; members that unregister themselves
	//      (settings groups and the like) find their entries already removed, which is fine
	//   5. with deletes forced immediate (UnloadScope), drop the context, flush postponed deletes,
	//      and only then free the library
	if (e.loaded) {
		guarded(e.manifest, e.module, "unload", [&] { e.instance->unload(*e.context); });
		e.loaded = false;
	}
	guarded(e.manifest, e.module, "destroy", [&] { e.instance->destroy(*e.context); });

	event::_detail::dispatchPending();
	modules::unload(e.module);

	if (e.editor_only_instance == nullptr) {
		ModuleScope scope(e.module);
		e.entry->destroy(e.instance);
	}
	e.editor_only_instance.reset();
	e.instance = nullptr;

	{
		event::_detail::UnloadScope unloading;
		e.context.reset();
		e.entry = nullptr;
		event::_detail::flushDeferred();
		e.library.unload();    // no-op when there was none
	}
	e.active = false;
	// its assets are gone with its mount
	if (assets::AssetManager::isInitialized()) {
		assets::AssetManager::get().reloadManifest();
	}
	TOAST_INFO("Extensions", "{} is not active anymore", e.manifest.name);
}

void ExtensionManager::activateAll() {
	for (auto& e : m_entries) {
		if (e->active) {
			continue;
		}
		if (m_disabled.contains(e->manifest.id)) {
			continue;
		}
		if (const Entry* missing = missingDependency(*e)) {
			e->error = std::format("it links against {}, which is not active", missing->manifest.name);
			TOAST_ERROR("Extensions", "{} is skipped: {}", e->manifest.name, e->error);
			continue;
		}
		activate(*e);
	}
	pruneReflection();
	event::send<event::ExtensionsChanged>();
}

void ExtensionManager::loadProject() {
	m_project_loaded = true;
	for (auto& e : m_entries) {
		if (e->active && !e->loaded) {
			guarded(e->manifest, e->module, "load", [&] { e->instance->load(*e->context); });
			e->loaded = true;
		}
	}
}

void ExtensionManager::windowCreated() {
	for (auto& e : m_entries) {
		if (e->active) {
			guarded(e->manifest, e->module, "windowCreated", [&] { e->instance->windowCreated(*e->context); });
		}
	}
}

void ExtensionManager::earlyTick() {
	ZoneScoped;
	for (auto& e : m_entries) {
		if (e->active) {
			guarded(e->manifest, e->module, "earlyTick", [&] { e->instance->earlyTick(*e->context); });
		}
	}
}

void ExtensionManager::tick() {
	ZoneScoped;
	for (auto& e : m_entries) {
		if (e->active) {
			guarded(e->manifest, e->module, "tick", [&] { e->instance->tick(*e->context); });
		}
	}
}

void ExtensionManager::fixedTick() {
	ZoneScoped;
	for (auto& e : m_entries) {
		if (e->active) {
			guarded(e->manifest, e->module, "fixedTick", [&] { e->instance->fixedTick(*e->context); });
		}
	}
}

void ExtensionManager::unloadProject() {
	for (auto& m_entrie : std::views::reverse(m_entries)) {
		auto& e = *m_entrie;
		if (e.active && e.loaded) {
			guarded(e.manifest, e.module, "unload", [&] { e.instance->unload(*e.context); });
			e.loaded = false;
		}
	}
	m_project_loaded = false;
}

void ExtensionManager::deactivateAll() {
	for (auto& m_entrie : std::views::reverse(m_entries)) {
		deactivate(*m_entrie);
	}
}

auto ExtensionManager::dependentsOf(const std::vector<std::string>& ids) const -> std::vector<std::string> {
	// fixed point: keep adding anything that depends on something in the set until nothing changes,
	// then report it in load order
	std::set<std::string> set(ids.begin(), ids.end());
	bool grew = true;
	while (grew) {
		grew = false;
		for (const auto& e : m_entries) {
			if (set.contains(e->manifest.id)) {
				continue;
			}
			if (std::ranges::any_of(e->dependencies, [&](const std::string& d) { return set.contains(d); })) {
				set.insert(e->manifest.id);
				grew = true;
			}
		}
	}
	std::vector<std::string> ordered;
	for (const auto& e : m_entries) {
		if (set.contains(e->manifest.id)) {
			ordered.push_back(e->manifest.id);
		}
	}
	return ordered;
}

auto ExtensionManager::recompile(const std::vector<std::string>& ids) -> bool {
	ZoneScoped;
	std::vector<std::string> wanted = ids;
	if (wanted.empty()) {
		for (const auto& e : m_entries) {
			wanted.push_back(e->manifest.id);
		}
	}
	const auto affected = dependentsOf(wanted);
	if (affected.empty()) {
		return true;
	}

	for (const auto& id : wanted) {
		if (const Entry* e = entryFor(id); e != nullptr && !e->manifest.editor_only) {
			progress(e->manifest.id, static_cast<i32>(Stage::queued), 0.0F, e->manifest.name);
		}
	}
	progress("", static_cast<i32>(Stage::queued), 0.0F, "");

	// phase 1, build (0-60% of the bar): everything that was asked for. Nothing has been unloaded yet,
	// so a failed build returns with the old code still running
	const f32 build_share = 0.6F;
	for (usize i = 0; i < wanted.size(); ++i) {
		Entry* e = entryFor(wanted[i]);
		if (e == nullptr) {
			continue;
		}
		const f32 span = build_share / static_cast<f32>(wanted.size());
		if (!buildOne(*e, span * static_cast<f32>(i), span)) {
			progress(
			    e->manifest.id,
			    static_cast<i32>(Stage::failed),
			    1.0F,
			    std::format("{} failed to build, nothing was reloaded", e->manifest.name)
			);
			return false;
		}
	}

	// phase 2, unload: let everyone react (the engine stashes the world as bytes), then deactivate the
	// affected closure dependents-first so nobody outlives a library it calls into
	progress("", static_cast<i32>(Stage::unload), build_share, "Saving and unloading");
	beforeReload(affected);
	for (const auto& it : std::views::reverse(affected)) {
		if (Entry* e = entryFor(it)) {
			progress(
			    e->manifest.id, static_cast<i32>(Stage::unload), build_share + 0.1F, std::format("Unloading {}", e->manifest.name)
			);
			deactivate(*e);
		}
	}

	// phase 3, load in dependency order, re-reading each manifest (it may have changed with the code),
	// and give load() straight away if a project is open. A failure skips that one and carries on
	bool ok = true;
	for (usize i = 0; i < affected.size(); ++i) {
		Entry* e = entryFor(affected[i]);
		if (e == nullptr) {
			continue;
		}
		progress(
		    e->manifest.id,
		    static_cast<i32>(Stage::load),
		    build_share + 0.2F + (0.1F * static_cast<f32>(i) / static_cast<f32>(affected.size())),
		    std::format("Loading {}", e->manifest.name)
		);
		if (auto updated = readManifest(e->source)) {
			e->manifest = *updated;
		}
		if (!activate(*e)) {
			ok = false;
			continue;
		}
		if (m_project_loaded) {
			guarded(e->manifest, e->module, "load", [&] { e->instance->load(*e->context); });
			e->loaded = true;
		}
	}

	pruneReflection();

	// phase 4, restore: the engine rebuilds the world from the stash, then everyone gets afterReload()
	progress("", static_cast<i32>(Stage::restore), 0.9F, "Restoring workspaces");
	afterReload(affected);
	event::send<event::ExtensionsChanged>();
	progress(
	    "",
	    static_cast<i32>(ok ? Stage::done : Stage::failed),
	    1.0F,
	    ok ? "Extensions reloaded" : "Some extensions could not be loaded"
	);
	return ok;
}

void ExtensionManager::writeReflection(const Entry& e) const {
	const auto source = e.install / "reflect.json";
	if (!std::filesystem::exists(source)) {
		return;
	}
	std::error_code ec;
	const auto dest = m_paths.cache / "reflect" / (e.manifest.id + ".json");
	std::filesystem::create_directories(dest.parent_path(), ec);
	std::filesystem::copy_file(source, dest, std::filesystem::copy_options::overwrite_existing, ec);

	// type_index.json maps qualified node type -> extension name. This extension's old entries are
	// dropped first, so a renamed or deleted type stops pointing here. Entries of extensions that are
	// gone from the project are kept on purpose: they let the engine say which extension a scene's
	// missing nodes need (see extensionOfType())
	const auto index_file = m_paths.cache / "reflect" / "type_index.json";
	auto index = readJson(index_file);
	if (!index.is_object()) {
		index = nlohmann::json::object();
	}
	for (auto it = index.begin(); it != index.end();) {
		if (it->is_string() && it->get<std::string>() == e.manifest.name) {
			it = index.erase(it);
		} else {
			++it;
		}
	}
	for (const auto& node : readJson(source).value("nodes", nlohmann::json::array())) {
		// a node in the global namespace has a null one
		const std::string ns =
		    node.contains("namespace") && node["namespace"].is_string() ? node["namespace"].get<std::string>() : std::string {};
		const std::string name = node.value("name", "");
		index[ns.empty() ? name : ns + "::" + name] = e.manifest.name;
	}
	writeJson(index_file, index);
}

void ExtensionManager::pruneReflection() const {
	// a game started from the project folder shares this cache, and it doesn't load the editor-only extensions
	if (runMode() != RunMode::editor) {
		return;
	}
	std::error_code ec;
	std::vector<std::filesystem::path> stale;
	for (const auto& file : std::filesystem::directory_iterator(m_paths.cache / "reflect", ec)) {
		// engine.json is the engine's own and type_index.json remembers removed extensions on purpose
		const auto id = file.path().stem().string();
		if (file.path().extension() != ".json" || id == "engine" || id == "type_index") {
			continue;
		}
		if (std::ranges::none_of(m_entries, [&](const auto& e) { return e->active && e->manifest.id == id; })) {
			stale.push_back(file.path());
		}
	}
	for (const auto& file : stale) {
		std::filesystem::remove(file, ec);
	}
}

auto ExtensionManager::extensionOfType(std::string_view type) const -> std::string {
	const auto index = readJson(m_paths.cache / "reflect" / "type_index.json");
	std::string key(type);
	if (key.starts_with("::")) {
		key.erase(0, 2);
	}
	return index.contains(key) ? index[key].get<std::string>() : std::string {};
}

void ExtensionManager::saveLock() {
	writeLock(m_paths.cache / "extensions_lock.json", m_lock);
}

void ExtensionManager::progress(const std::string& id, i32 stage, f32 fraction, std::string message) const {
	event::send<event::ExtensionReloadProgress>(
	    id, static_cast<Stage>(stage), std::clamp(fraction, 0.0F, 1.0F), std::move(message)
	);
	if (on_progress) {
		on_progress();
	}
}

void ExtensionManager::checkUpdates() {
	for (auto& e : m_entries) {
		if (e->overridden || e->installed || git::isTag(e->source, e->version)) {
			continue;    // pinned tags and local folders never update
		}
		if (!git::fetch(e->source)) {
			continue;
		}
		std::optional<std::string> latest;
		if (e->version == "latest") {
			if (auto tag = git::latestTag(e->source)) {
				latest = git::resolve(e->source, *tag);
			} else {
				latest = git::resolve(e->source, "origin/HEAD");
			}
		} else {
			latest = git::resolve(e->source, "origin/" + e->version);
		}
		const auto& lock = m_lock[e->manifest.id];
		if (latest && *latest != lock.commit && *latest != lock.skipped_commit) {
			TOAST_INFO("Extensions", "{} has an update ({} -> {})", e->manifest.name, lock.commit.substr(0, 8), latest->substr(0, 8));
			event::send<event::ExtensionUpdateAvailable>(e->manifest.id, e->manifest.name, lock.commit, *latest, e->version);
		}
	}
}

auto ExtensionManager::update(const std::string& id) -> bool {
	Entry* e = entryFor(id);
	if (e == nullptr || e->overridden) {
		return false;
	}
	auto& lock = m_lock[id];
	lock.commit.clear();    // forget the lock so the version resolves again
	lock.skipped_commit.clear();
	if (!checkoutVersion(*e)) {
		return false;
	}
	saveLock();
	return recompile({id});
}

void ExtensionManager::skipUpdate(const std::string& id) {
	Entry* e = entryFor(id);
	if (e == nullptr) {
		return;
	}
	std::optional<std::string> latest = e->version == "latest" && git::latestTag(e->source)
	                                        ? git::resolve(e->source, *git::latestTag(e->source))
	                                        : git::resolve(e->source, "origin/" + e->version);
	if (latest) {
		m_lock[id].skipped_commit = *latest;
		saveLock();
	}
}

auto ExtensionManager::list() const -> std::vector<Info> {
	std::vector<Info> out;
	for (const auto& e : m_entries) {
		const auto lock = m_lock.find(e->manifest.id);
		out.push_back(
		    Info {
		      .manifest = e->manifest,
		      .url = e->url,
		      .version = e->version,
		      .commit = lock != m_lock.end() ? lock->second.commit : std::string {},
		      .override_folder = e->overridden ? e->source : std::filesystem::path {},
		      .source = e->source,
		      .install = e->install,
		      .required_by_project = e->required_by_project,
		      .loaded = e->active,
		      .enabled = !m_disabled.contains(e->manifest.id),
		      .error = e->error,
		    }
		);
	}
	return out;
}

auto ExtensionManager::add(const std::string& url, const std::string& version) -> bool {
	auto requirements = readRequirements(m_paths.project_file);
	const auto key = normalizeUrl(url);
	if (std::ranges::any_of(requirements, [&](const Requirement& r) { return normalizeUrl(r.url) == key; })) {
		TOAST_WARN("Extensions", "{} is already in the project", url);
		return true;
	}
	requirements.push_back({url, version.empty() ? "latest" : version});
	if (!writeRequirements(m_paths.project_file, requirements)) {
		return false;
	}
	const bool ok = resolve(true) && buildAll();
	activateAll();
	if (m_project_loaded) {
		loadProject();
	}
	// nothing was unloaded, so no reload hooks ran; without this, Lua's Events table misses the new events
	if (on_added) {
		on_added();
	}
	return ok;
}

auto ExtensionManager::remove(const std::string& id_or_url) -> bool {
	auto requirements = readRequirements(m_paths.project_file);
	std::string url = id_or_url;
	if (const Entry* e = entryFor(id_or_url)) {
		url = e->url;
	}
	const auto key = normalizeUrl(url);
	const auto before = requirements.size();
	std::erase_if(requirements, [&](const Requirement& r) { return normalizeUrl(r.url) == key; });
	if (requirements.size() == before) {
		return false;
	}
	if (!writeRequirements(m_paths.project_file, requirements)) {
		return false;
	}
	// unload the removed extension and its dependents, re-resolve without network (the removed one
	// drops out, transitive users of it may stay if something else still wants them), reactivate
	std::vector<std::string> affected;
	for (auto& e : m_entries) {
		if (normalizeUrl(e->url) == key) {
			affected = dependentsOf({e->manifest.id});
			progress(e->manifest.id, static_cast<i32>(Stage::unload), 0.0F, std::format("Removing {}", e->manifest.name));
			beforeReload(affected);
			for (const auto& it : std::views::reverse(affected)) {
				if (Entry* d = entryFor(it)) {
					deactivate(*d);
				}
			}
			break;
		}
	}
	resolve(false);
	activateAll();
	if (m_project_loaded) {
		loadProject();
	}
	afterReload(affected);
	return true;
}

auto ExtensionManager::setOverride(const std::string& id, const std::filesystem::path& folder) -> bool {
	const auto manifest = readManifest(folder);
	if (!manifest || manifest->id != id) {
		TOAST_ERROR("Extensions", "{} is not a folder of the extension {}", folder.string(), id);
		return false;
	}
	m_overrides[id] = folder;
	writeOverrides(m_paths.cache / "extensions_overrides.json", m_overrides);
	if (Entry* e = entryFor(id)) {
		e->source = folder;
		e->overridden = true;
		return recompile({id});
	}
	return true;
}

auto ExtensionManager::setEnabled(const std::string& id, bool enabled) -> bool {
	Entry* target = entryFor(id);
	if (target == nullptr || m_disabled.contains(id) == !enabled) {
		return target != nullptr;
	}
	if (enabled) {
		m_disabled.erase(id);
	} else {
		m_disabled.insert(id);
	}
	writeDisabled(m_paths.cache / "extensions_disabled.json", m_disabled);

	// same shape as recompile(): unload the extension and its dependents, then bring back whatever is
	// still enabled and not blocked by a switched-off library it links against, building if needed
	const auto affected = dependentsOf({id});
	progress(
	    id, static_cast<i32>(Stage::unload), 0.0F, std::format("{} {}", enabled ? "Enabling" : "Disabling", target->manifest.name)
	);
	beforeReload(affected);
	for (const auto& it : std::views::reverse(affected)) {
		if (Entry* e = entryFor(it)) {
			deactivate(*e);
		}
	}

	bool ok = true;
	for (const auto& name : affected) {
		Entry* e = entryFor(name);
		if (e == nullptr) {
			continue;
		}
		if (m_disabled.contains(name)) {
			e->error.clear();
			continue;
		}
		if (const Entry* missing = missingDependency(*e)) {
			e->error = std::format("it links against {}, which is switched off", missing->manifest.name);
			continue;
		}
		if (needsBuild(*e) && !buildOne(*e, 0.0F, 1.0F)) {
			ok = false;
			continue;
		}
		if (auto updated = readManifest(e->source)) {
			e->manifest = *updated;
		}
		if (!activate(*e)) {
			ok = false;
			continue;
		}
		if (m_project_loaded) {
			guarded(e->manifest, e->module, "load", [&] { e->instance->load(*e->context); });
			e->loaded = true;
		}
	}
	pruneReflection();
	afterReload(affected);
	event::send<event::ExtensionsChanged>();
	progress("", static_cast<i32>(ok ? Stage::done : Stage::failed), 1.0F, ok ? "Done" : "Some extensions could not be loaded");
	return ok;
}

auto ExtensionManager::clearOverride(const std::string& id) -> bool {
	if (m_overrides.erase(id) == 0) {
		return false;
	}
	writeOverrides(m_paths.cache / "extensions_overrides.json", m_overrides);
	if (Entry* e = entryFor(id)) {
		e->source = m_paths.cache / "extensions" / id / "src";
		e->overridden = false;
		if (!findManifest(e->source) && !fetch(e->url)) {
			return false;
		}
		checkoutVersion(*e);
		return recompile({id});
	}
	return true;
}

}

/**
 * @file manifest.cpp
 *
 * `xmake/rules/modules/toast/manifest.lua` has a second, much smaller
 * manifest reader for the build side. It only reads top-level string keys
 * and the `dependencies` array with patterns, not real TOML, so keep
 * manifests simple: one key per line, strings in quotes.
 *
 * @ingroup api_extensions
 */

#include "manifest.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <toast/log.hpp>
#include <toml++/toml.hpp>
#include <vector>

namespace toast::extensions {

namespace _detail {

/**
 * @brief Reads a whole file as bytes
 * @param file Path
 * @return Contents, or nothing if it can't be opened
 */
static auto readText(const std::filesystem::path& file) -> std::optional<std::string> {
	std::ifstream in(file, std::ios::binary);
	if (!in) {
		return std::nullopt;
	}
	std::stringstream buffer;
	buffer << in.rdbuf();
	return buffer.str();
}

/**
 * @brief Writes a file, creating its folder; logs on failure
 * @param file Path
 * @param text Contents, written byte for byte
 * @return `true` if it was written
 */
static auto writeText(const std::filesystem::path& file, std::string_view text) -> bool {
	std::error_code ec;
	std::filesystem::create_directories(file.parent_path(), ec);
	std::ofstream out(file, std::ios::binary | std::ios::trunc);
	if (!out) {
		TOAST_ERROR("Extensions", "Could not write {}", file.string());
		return false;
	}
	out << text;
	return static_cast<bool>(out);
}

/**
 * @param id Candidate `id`
 * @return `true` if it's non-empty and only lowercase letters, digits, `.`, `_` and `-`
 */
static auto validId(std::string_view id) -> bool {
	return !id.empty() && std::ranges::all_of(id, [](char c) {
		return std::islower(static_cast<unsigned char>(c)) || std::isdigit(static_cast<unsigned char>(c)) || c == '.' || c == '_' ||
		       c == '-';
	});
}

/**
 * @param text Any text
 * @return It without leading and trailing spaces, tabs and `\r`
 */
static auto trimmed(std::string_view text) -> std::string_view {
	const auto first = text.find_first_not_of(" \t\r");
	if (first == std::string_view::npos) {
		return {};
	}
	return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

/**
 * @param target Dependency text
 * @return `true` for `scheme://...` and `git@...`; everything else is a folder
 */
static auto isUrl(std::string_view target) -> bool {
	return target.contains("://") || target.starts_with("git@");
}

/**
 * @param text UTF-8 path text
 * @return A path that keeps non-ASCII characters on Windows
 */
static auto utf8Path(std::string_view text) -> std::filesystem::path {
	return {std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size())};
}

/**
 * @param path Any path
 * @return It as UTF-8 with forward slashes
 */
static auto utf8String(const std::filesystem::path& path) -> std::string {
	const auto text = path.generic_u8string();
	return {reinterpret_cast<const char*>(text.data()), text.size()};
}

/**
 * @brief Quotes text as a TOML string
 *
 * Literal strings (single quotes, no escapes) unless the text has a single
 * quote of its own, so Windows paths stay readable.
 *
 * @param text Raw text
 * @return The TOML string, quotes included
 */
static auto tomlString(std::string_view text) -> std::string {
	if (!text.contains('\'')) {
		return std::format("'{}'", text);
	}
	std::string out = "\"";
	for (const char c : text) {
		if (c == '"' || c == '\\') {
			out += '\\';
		}
		out += c;
	}
	return out + "\"";
}

/**
 * @brief Picks the manifest among a folder's `.toast` files, without the `lib` fallback
 *
 * Files are tried in sorted order and fully parsed; one that doesn't parse
 * is skipped silently here and only reported if readManifest() ends up on it.
 *
 * @param folder Folder to look in
 * @return First file with an `id` key, or nothing
 */
static auto scanManifest(const std::filesystem::path& folder) -> std::optional<std::filesystem::path> {
	std::error_code ec;
	if (!std::filesystem::is_directory(folder, ec)) {
		return std::nullopt;
	}
	std::vector<std::filesystem::path> candidates;
	for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
		if (entry.is_regular_file() && entry.path().extension() == ".toast") {
			candidates.push_back(entry.path());
		}
	}
	std::ranges::sort(candidates);
	for (const auto& file : candidates) {
		try {
			if (toml::parse_file(file.string()).contains("id")) {
				return file;
			}
		} catch (const toml::parse_error&) {
			continue;    // readManifest reports it when it is the one
		}
	}
	return std::nullopt;
}

/**
 * @param ns Candidate `namespace`
 * @return `true` if it starts with a letter and is only lowercase letters, digits and `_`
 */
static auto validNamespace(std::string_view ns) -> bool {
	return !ns.empty() && std::isalpha(static_cast<unsigned char>(ns.front())) && std::ranges::all_of(ns, [](char c) {
		return std::islower(static_cast<unsigned char>(c)) || std::isdigit(static_cast<unsigned char>(c)) || c == '_';
	});
}

}

using namespace _detail;

auto parseDependency(std::string_view text, const std::filesystem::path& base) -> Requirement {
	Requirement r;
	text = trimmed(text);
	r.spec = text;
	// a url may carry its version after a space, a folder is the whole text
	if (isUrl(text)) {
		const auto space = text.find_first_of(" \t");
		r.url = text.substr(0, space);
		if (space != std::string_view::npos && !trimmed(text.substr(space)).empty()) {
			r.version = trimmed(text.substr(space));
		}
		return r;
	}
	auto folder = utf8Path(text);
	if (folder.is_relative()) {
		folder = base / folder;
	}
	r.path = utf8String(folder.lexically_normal());
	while (r.path.size() > 1 && r.path.back() == '/') {
		r.path.pop_back();
	}
	r.url = "local:" + r.path;
	return r;
}

auto findManifest(const std::filesystem::path& folder) -> std::optional<std::filesystem::path> {
	if (auto found = scanManifest(folder)) {
		return found;
	}
	// the game code in lib is described by the project file next to it
	auto normal = folder.lexically_normal();
	if (!normal.has_filename()) {
		normal = normal.parent_path();
	}
	if (normal.filename() == "lib") {
		return scanManifest(normal.parent_path());
	}
	return std::nullopt;
}

/**
 * @brief Builds an ExtensionManifest from a parsed TOML table and validates it
 *
 * Missing keys take the defaults listed on ExtensionManifest. Unknown keys
 * are ignored, so a project file (which has other sections) reads fine.
 *
 * @param table  Parsed manifest
 * @param folder Recorded as ExtensionManifest::root
 * @param base   Folder that relative dependency paths are resolved against
 * @param origin File name for error messages
 * @return The manifest, or nothing (with an error logged) when `name`, `id` or `namespace` is bad
 */
auto manifestFromTable(
    const toml::table& table, const std::filesystem::path& folder, const std::filesystem::path& base, const std::string& origin
) -> std::optional<ExtensionManifest>;

auto readManifest(const std::filesystem::path& folder) -> std::optional<ExtensionManifest> {
	const auto found = findManifest(folder);
	if (!found) {
		TOAST_ERROR("Extensions", "{} has no manifest (a .toast file with an `id`)", folder.string());
		return std::nullopt;
	}
	const auto& file = *found;
	toml::table table;
	try {
		table = toml::parse_file(file.string());
	} catch (const toml::parse_error& e) {
		TOAST_ERROR("Extensions", "{} is not valid: {}", file.string(), e.description());
		return std::nullopt;
	}
	return manifestFromTable(table, folder, file.parent_path(), file.string());
}

auto readManifestText(std::string_view text, const std::filesystem::path& root, const std::string& origin)
    -> std::optional<ExtensionManifest> {
	toml::table table;
	try {
		table = toml::parse(text);
	} catch (const toml::parse_error& e) {
		TOAST_ERROR("Extensions", "{} is not valid: {}", origin, e.description());
		return std::nullopt;
	}
	return manifestFromTable(table, root, root, origin);
}

auto manifestFromTable(
    const toml::table& table, const std::filesystem::path& folder, const std::filesystem::path& base, const std::string& origin
) -> std::optional<ExtensionManifest> {
	// read every key with its default first, then validate the required ones at the end: `name` and
	// `id` share one error message, `namespace` has its own
	ExtensionManifest m;
	m.root = folder;
	m.name = table["name"].value_or(std::string {});
	m.author = table["author"].value_or(std::string {});
	m.id = table["id"].value_or(std::string {});
	m.ns = table["namespace"].value_or(std::string {});
	if (const auto* version = table["version"].as_array()) {
		for (usize i = 0; i < std::min<usize>(3, version->size()); ++i) {
			m.version[i] = static_cast<u32>((*version)[i].value_or(0));
		}
	}
	if (const auto* deps = table["dependencies"].as_array()) {
		for (const auto& dep : *deps) {
			if (auto text = dep.value<std::string>()) {
				// folders are kept absolute so they read the same from anywhere
				const auto r = parseDependency(*text, base);
				if (!r.path.empty()) {
					m.dependencies.push_back(r.path);
				} else {
					m.dependencies.push_back(r.version == "latest" ? r.url : r.url + " " + r.version);
				}
			}
		}
	}
	m.color = table["Metadata"]["color"].value_or(std::string {});
	m.icon = table["Metadata"]["icon"].value_or(std::string {"puzzle"});
	m.description = table["Metadata"]["description"].value_or(std::string {});
	m.order = static_cast<i8>(std::clamp<i64>(table["Config"]["order"].value_or(0), -128, 127));
	m.after_dependencies = table["Config"]["after_dependencies"].value_or(false);
	m.editor_only = table["Config"]["editor_only"].value_or(false);

	if (m.name.empty() || !validId(m.id)) {
		TOAST_ERROR("Extensions", "{}: `name` and a lowercase `id` (letters, digits, '.', '_', '-') are required", origin);
		return std::nullopt;
	}
	if (!validNamespace(m.ns)) {
		TOAST_ERROR("Extensions", "{}: `namespace` must be a lowercase identifier (it is the Lua and C++ namespace)", origin);
		return std::nullopt;
	}
	return m;
}

auto readRequirements(const std::filesystem::path& project_file) -> std::vector<Requirement> {
	std::vector<Requirement> out;
	toml::table table;
	try {
		table = toml::parse_file(project_file.string());
	} catch (const toml::parse_error& e) {
		TOAST_ERROR("Extensions", "{} is not valid: {}", project_file.string(), e.description());
		return out;
	}
	// explicit dependencies, in file order. Blank or non-string entries are skipped with a warning
	const auto root = project_file.parent_path();
	if (table.contains("Extension")) {
		TOAST_ERROR(
		    "Extensions", "{} uses [[Extension]] tables, list each url or folder in `dependencies` instead", project_file.string()
		);
	}
	if (const auto* list = table["dependencies"].as_array()) {
		for (const auto& item : *list) {
			const auto text = item.value<std::string>();
			if (!text || trimmed(*text).empty()) {
				TOAST_WARN("Extensions", "{} has a dependency that is not a url or a folder", project_file.string());
				continue;
			}
			out.push_back(parseDependency(*text, root));
		}
	}

	// the game code in lib is built as an extension with the project file as its manifest
	std::error_code ec;
	const auto lib = root / "lib";
	if (std::filesystem::is_regular_file(lib / "xmake.lua", ec)) {
		bool leftover = false;
		for (const auto& entry : std::filesystem::directory_iterator(lib, ec)) {
			if (entry.is_regular_file() && entry.path().extension() == ".toast") {
				TOAST_ERROR(
				    "Extensions",
				    "{} is a second manifest, move what it has into {} and delete it",
				    entry.path().string(),
				    project_file.filename().string()
				);
				leftover = true;
			}
		}
		if (!leftover) {
			out.push_back({.url = "local:lib", .path = "lib", .spec = "lib", .project = true});
		}
	}
	return out;
}

auto writeRequirements(const std::filesystem::path& project_file, const std::vector<Requirement>& requirements) -> bool {
	auto text = readText(project_file);
	if (!text) {
		TOAST_ERROR("Extensions", "Could not read {}", project_file.string());
		return false;
	}

	// build the new array text: one entry per line, the original spelling when we have it, so a user's
	// relative folder or url stays exactly as they typed it
	std::string list = "dependencies = [";
	for (const auto& r : requirements) {
		if (r.project) {
			continue;
		}
		std::string spec = r.spec;
		if (spec.empty()) {
			if (!r.path.empty()) {
				spec = r.path;
			} else {
				spec = r.version.empty() || r.version == "latest" ? r.url : r.url + " " + r.version;
			}
		}
		list += "\n\t" + tomlString(spec) + ",";
	}
	list += list.ends_with('[') ? "]" : "\n]";
	const bool crlf = text->contains("\r\n");
	const auto lines = [crlf](std::string value) {
		if (crlf) {
			for (usize at = value.find('\n'); at != std::string::npos; at = value.find('\n', at + 2)) {
				value.insert(at, 1, '\r');
			}
		}
		return value;
	};

	// only the array changes so the rest of the file keeps its comments and layout.
	// Scan line by line through the top-level keys (they end at the first `[section]` header) looking for
	// `dependencies =`. `begin` is where that key starts, `first_section` where top-level keys end
	std::string& s = *text;
	usize line = 0;
	usize begin = std::string::npos;
	usize first_section = std::string::npos;
	while (line < s.size()) {
		const usize end = std::min(s.find('\n', line), s.size());
		const auto content = trimmed(std::string_view(s).substr(line, end - line));
		if (content.starts_with('[')) {
			first_section = line;
			break;
		}
		if (content.starts_with("dependencies")) {
			const auto rest = trimmed(content.substr(std::string_view("dependencies").size()));
			if (rest.starts_with('=')) {
				begin = line + (content.data() - (s.data() + line));
				break;
			}
		}
		line = end + 1;
	}

	// no key yet: insert the array at the end of the top-level block (before the first section, or at
	// EOF), padding with newlines so it doesn't glue onto the neighboring lines
	if (begin == std::string::npos) {
		const usize at = first_section == std::string::npos ? s.size() : first_section;
		std::string insert = list + "\n";
		if (at > 0 && s[at - 1] != '\n') {
			insert = "\n" + insert;
		}
		if (first_section != std::string::npos) {
			insert += '\n';
		}
		s.insert(at, lines(insert));
	} else {
		// existing key: find its closing `]` with a tiny lexer that skips quoted strings (honouring `\"`
		// escapes in basic strings) and `#` comments, since a `]` can appear in either. Then replace
		// everything from the key to that bracket
		usize i = s.find('[', begin);
		char quote = 0;
		for (; i < s.size(); ++i) {
			const char c = s[i];
			if (quote != 0) {
				if (c == '\\' && quote == '"') {
					++i;
				} else if (c == quote) {
					quote = 0;
				}
			} else if (c == '\'' || c == '"') {
				quote = c;
			} else if (c == '#') {
				i = std::min(s.find('\n', i), s.size() - 1);
			} else if (c == ']') {
				break;
			}
		}
		if (i >= s.size()) {
			TOAST_ERROR("Extensions", "The dependencies of {} are not closed with ]", project_file.string());
			return false;
		}
		s.replace(begin, i + 1 - begin, lines(list));
	}
	return writeText(project_file, s);
}

auto readLock(const std::filesystem::path& file) -> Lock {
	Lock lock;
	const auto text = readText(file);
	if (!text) {
		return lock;
	}
	try {
		const auto json = nlohmann::json::parse(*text);
		for (const auto& [id, value] : json.items()) {
			lock[id] = LockEntry {
			  .url = value.value("url", ""),
			  .version = value.value("version", ""),
			  .commit = value.value("commit", ""),
			  .built_commit = value.value("built_commit", ""),
			  .skipped_commit = value.value("skipped_commit", ""),
			};
		}
	} catch (const std::exception& e) {
		TOAST_WARN("Extensions", "{} is not valid json ({}), it will be rebuilt", file.string(), e.what());
	}
	return lock;
}

auto writeLock(const std::filesystem::path& file, const Lock& lock) -> bool {
	nlohmann::ordered_json json = nlohmann::ordered_json::object();
	for (const auto& [id, e] : lock) {
		json[id] = {
		  {           "url",            e.url},
		  {       "version",        e.version},
		  {        "commit",         e.commit},
		  {  "built_commit",   e.built_commit},
		  {"skipped_commit", e.skipped_commit},
		};
	}
	return writeText(file, json.dump(2) + "\n");
}

auto readOverrides(const std::filesystem::path& file) -> Overrides {
	Overrides overrides;
	const auto text = readText(file);
	if (!text) {
		return overrides;
	}
	try {
		for (const auto& [id, value] : nlohmann::json::parse(*text).items()) {
			if (value.is_string()) {
				overrides[id] = std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(value.get<std::string>().c_str())));
			}
		}
	} catch (const std::exception& e) { TOAST_WARN("Extensions", "{} is not valid json: {}", file.string(), e.what()); }
	return overrides;
}

auto writeOverrides(const std::filesystem::path& file, const Overrides& overrides) -> bool {
	nlohmann::ordered_json json = nlohmann::ordered_json::object();
	for (const auto& [id, folder] : overrides) {
		const auto utf8 = folder.generic_u8string();
		json[id] = std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
	}
	return writeText(file, json.dump(2) + "\n");
}

auto readDisabled(const std::filesystem::path& file) -> std::set<std::string, std::less<>> {
	std::set<std::string, std::less<>> disabled;
	const auto text = readText(file);
	if (!text) {
		return disabled;
	}
	try {
		for (const auto& value : nlohmann::json::parse(*text)) {
			if (value.is_string()) {
				disabled.insert(value.get<std::string>());
			}
		}
	} catch (const std::exception& e) { TOAST_WARN("Extensions", "{} is not valid json: {}", file.string(), e.what()); }
	return disabled;
}

auto writeDisabled(const std::filesystem::path& file, const std::set<std::string, std::less<>>& disabled) -> bool {
	nlohmann::ordered_json json = nlohmann::ordered_json::array();
	for (const auto& id : disabled) {
		json.push_back(id);
	}
	return writeText(file, json.dump(2) + "\n");
}

auto normalizeUrl(std::string_view url) -> std::string {
	std::string out(url);
	for (std::string_view prefix : {"https://", "http://", "ssh://", "git://"}) {
		if (out.starts_with(prefix)) {
			out.erase(0, prefix.size());
		}
	}
	if (const auto at = out.find('@'); at != std::string::npos && at < out.find('/')) {
		out.erase(0, at + 1);
	}
	if (const auto colon = out.find(':'); colon != std::string::npos && colon < out.find('/')) {
		out[colon] = '/';
	}
	if (out.ends_with(".git")) {
		out.resize(out.size() - 4);
	}
	while (!out.empty() && out.back() == '/') {
		out.pop_back();
	}
	std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return out;
}

}

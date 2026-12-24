// clang-format off
/**
 * @file manifest.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief Reading and writing the files the extension manager keeps: manifests, the project's dependency list, the lock,
 * overrides, the disabled list
 *
 * Files involved, for a project at `P` with cache folder `C`:
 *
 * | File | Format | What's in it |
 * |------|--------|--------------|
 * | `P/<name>.toast` | TOML | The project file. Its top-level `dependencies` array lists the extensions the project wants. |
 * | `<ext>/<name>.toast` | TOML | An extension manifest, see ExtensionManifest. |
 * | `C/extensions_lock.json` | JSON | Per id: url, requested version, checked-out commit, commit last built, commit the user skipped. |
 * | `C/extensions_overrides.json` | JSON | Per id: a local folder to use instead of the git checkout. |
 * | `C/extensions_disabled.json` | JSON | Array of ids switched off. |
 *
 * @ingroup api_extensions
 */
// clang-format on

#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <toast/extensions/extension.hpp>
#include <vector>

/// Finding, building, loading and ordering extensions; engine-internal
namespace toast::extensions {

/**
 * @brief One entry of a `dependencies` array, parsed
 *
 * A string with `://` in it, or one starting with `git@`, is a url, and may
 * be followed by whitespace and a version (tag, branch or commit):
 * `"https://github.com/me/toast-fmod v1.2"`. Anything else is a folder,
 * relative to the file it's written in.
 */
struct Requirement {
	std::string url;     ///< Git url, or `local:<path>` for a folder
	std::string version =
	    "latest";        ///< Tag, branch or commit; `latest` means the highest tag, or the default branch when there are no tags
	std::string path;    ///< Absolute (or project-relative for `lib`) folder; empty for urls
	std::string spec;    ///< The text exactly as written, kept so rewriting the file doesn't change it
	bool project = false;    ///< The project's own `lib/` game code, added implicitly; never written back
};

/**
 * @brief Parses one `dependencies` string
 * @param text Entry as written
 * @param base Folder that relative paths are relative to
 * @return The requirement, never fails; a bad folder is caught later when no manifest is found there
 */
[[nodiscard]]
auto parseDependency(std::string_view text, const std::filesystem::path& base) -> Requirement;

/**
 * @brief Finds the manifest file of a folder
 *
 * The first `*.toast` in sorted order that parses and has an `id` key. For a
 * folder named `lib` with no manifest of its own, the project file one level
 * up is used, since a project's game code is built as an extension described
 * by the project file.
 *
 * @param folder Folder to search (not recursive)
 * @return The file, or nothing
 */
[[nodiscard]]
auto findManifest(const std::filesystem::path& folder) -> std::optional<std::filesystem::path>;

/**
 * @brief Finds and parses the manifest of a folder, logging what's wrong if it can't
 * @param folder Extension folder
 * @return The manifest, or nothing if there's none, it isn't valid TOML, or `name`, `id` or `namespace` is missing or malformed
 */
[[nodiscard]]
auto readManifest(const std::filesystem::path& folder) -> std::optional<ExtensionManifest>;

/**
 * @brief Parses manifest text that isn't on disk, such as one read from `configs.pak` in a shipped game
 * @param text   TOML text
 * @param root   Folder to record as the manifest's root, and base for relative dependencies
 * @param origin Name to use in error messages
 * @return The manifest, or nothing on error
 */
[[nodiscard]]
auto readManifestText(std::string_view text, const std::filesystem::path& root, const std::string& origin)
    -> std::optional<ExtensionManifest>;

/**
 * @brief Reads the project file's `dependencies`, plus the implicit `lib/` game extension
 *
 * If `lib/xmake.lua` exists, a requirement for `lib` is appended with
 * `project` set. If `lib/` also has a `.toast` file of its own, that's an
 * error (the project file is the manifest) and `lib` is left out. A
 * leftover `[[Extension]]` table from the old format is reported but not
 * read.
 *
 * @param project_file Path to the project's `.toast` file
 * @return The requirements in file order, empty if the file doesn't parse
 */
[[nodiscard]]
auto readRequirements(const std::filesystem::path& project_file) -> std::vector<Requirement>;

/**
 * @brief Rewrites only the `dependencies` array of the project file
 *
 * Comments, layout and line endings elsewhere in the file are kept. If the
 * file has no top-level `dependencies`, the array is inserted before the
 * first `[section]`.
 *
 * @param project_file Path to the project's `.toast` file
 * @param requirements New list; `project` entries are skipped
 * @return `false` if the file can't be read or written, or its array isn't closed
 */
auto writeRequirements(const std::filesystem::path& project_file, const std::vector<Requirement>& requirements) -> bool;

/// What the lock remembers about one extension
struct LockEntry {
	std::string url;               ///< Url it came from; how a url is mapped back to an id before cloning
	std::string version;           ///< Version that was requested when `commit` was picked
	std::string commit;            ///< Commit checked out, reused as long as `version` doesn't change
	std::string built_commit;      ///< Commit the installed library was built from; a mismatch means rebuild
	std::string skipped_commit;    ///< Update the user dismissed; not offered again
};

/// Lock file contents, by manifest id
using Lock = std::map<std::string, LockEntry, std::less<>>;
/// Local folder overrides, by manifest id
using Overrides = std::map<std::string, std::filesystem::path, std::less<>>;

/**
 * @brief Reads `extensions_lock.json`
 * @param file Path to the lock
 * @return Its entries; empty if it's missing, and empty with a warning if it isn't valid JSON (it'll be rewritten)
 */
[[nodiscard]]
auto readLock(const std::filesystem::path& file) -> Lock;
/**
 * @brief Writes `extensions_lock.json`, pretty-printed with 2 spaces
 * @param file Path
 * @param lock Entries
 * @return `false` if the file can't be written
 */
auto writeLock(const std::filesystem::path& file, const Lock& lock) -> bool;

/**
 * @brief Reads `extensions_overrides.json`
 * @param file Path
 * @return id to folder; non-string values are skipped
 */
[[nodiscard]]
auto readOverrides(const std::filesystem::path& file) -> Overrides;
/**
 * @brief Writes `extensions_overrides.json` with UTF-8 forward-slash paths
 * @param file      Path
 * @param overrides id to folder
 * @return `false` if the file can't be written
 */
auto writeOverrides(const std::filesystem::path& file, const Overrides& overrides) -> bool;

/**
 * @brief Reads `extensions_disabled.json`
 * @param file Path
 * @return The disabled ids
 */
[[nodiscard]]
auto readDisabled(const std::filesystem::path& file) -> std::set<std::string, std::less<>>;
/**
 * @brief Writes `extensions_disabled.json`
 * @param file     Path
 * @param disabled Ids
 * @return `false` if the file can't be written
 */
auto writeDisabled(const std::filesystem::path& file, const std::set<std::string, std::less<>>& disabled) -> bool;

/**
 * @brief Reduces a git url to a comparable key
 *
 * Strips the scheme, any `user@`, a trailing `.git` and slashes, turns the
 * `host:path` of scp-style urls into `host/path`, and lowercases it all. So
 * `git@github.com:Me/Repo.git` and `https://github.com/me/repo` compare equal.
 *
 * @param url Any url
 * @return The key
 */
[[nodiscard]]
auto normalizeUrl(std::string_view url) -> std::string;

}

/**
 * @file sources.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief Where extension code comes from and how it gets into the process: git, xmake and the dynamic loader
 *
 * Everything here shells out (`git`, `xmake`) through toast::process and
 * blocks until the tool exits, so it all runs on the main thread during
 * startup or a reload. Both tools must be on `PATH`.
 *
 * @ingroup api_extensions
 */

#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <toast/extensions/extension.hpp>
#include <vector>

namespace toast::extensions {

/// Thin wrappers over the `git` command line, output goes to the log at trace level
namespace git {

/**
 * @brief `git clone --quiet url folder`, creating the parent folder
 * @param url    Repository url
 * @param folder Destination; must not exist or be empty
 * @return `true` if git exited with 0
 */
auto clone(const std::string& url, const std::filesystem::path& folder) -> bool;

/**
 * @brief `git fetch --quiet --tags --force origin`
 * @param repo Checkout folder
 * @return `true` if git exited with 0
 */
auto fetch(const std::filesystem::path& repo) -> bool;

/**
 * @brief Returns the highest tag by version number
 *
 * Tags are compared by the sequence of numbers in them, so `v1.10` beats
 * `v1.9`, and `release-2` beats `v1.9`. Text between numbers is ignored.
 *
 * @param repo Checkout folder
 * @return The tag name, or nothing if there are no tags
 */
auto latestTag(const std::filesystem::path& repo) -> std::optional<std::string>;

/**
 * @brief `git rev-parse --verify` of `ref^{commit}`
 * @param repo Checkout folder
 * @param ref  Tag, branch, `origin/<branch>` or commit
 * @return The full commit hash, or nothing if the ref doesn't exist
 */
auto resolve(const std::filesystem::path& repo, const std::string& ref) -> std::optional<std::string>;

/**
 * @brief Tells whether `name` is a tag (as opposed to a branch or commit)
 * @param repo Checkout folder
 * @param name Ref name
 * @return `true` if `refs/tags/<name>` exists
 */
auto isTag(const std::filesystem::path& repo, const std::string& name) -> bool;

/**
 * @brief Checks out a commit, detached
 * @param repo   Checkout folder
 * @param commit Commit hash or ref
 * @return `true` if git exited with 0
 */
auto checkout(const std::filesystem::path& repo, const std::string& commit) -> bool;

/**
 * @brief Returns the checked-out commit
 * @param repo Checkout folder
 * @return The hash of HEAD, or nothing
 */
auto head(const std::filesystem::path& repo) -> std::optional<std::string>;

}

/// Everything build() needs to configure, build and install one extension with xmake
struct BuildRequest {
	std::filesystem::path source;     ///< Extension folder with its xmake.lua; the working directory
	std::filesystem::path install;    ///< `xmake install -o` target, `<cache>/extensions/<id>/out`
	std::filesystem::path sdk;        ///< Engine SDK; passed as `--toast_sdk` and the `TOAST_SDK` env var
	std::string dependencies;         ///< Install folders of all dependencies, `;`-separated, dependencies of dependencies first
	                                  ///< (`--toast_deps`)
	std::filesystem::path project_bin;    ///< Project `bin/` that extra runtime files are copied to (`--toast_bin`)
	std::string mode = "releasedbg";      ///< xmake mode; the extension manager passes engineBuildMode()
	bool rebuild = false;    ///< `xmake build -r`: the engine changed under it, so nothing compiled before can be trusted
	std::function<void(std::string_view line)> on_line;    ///< Gets every output line, for showing progress; optional
};

/**
 * @brief Runs `xmake f`, `xmake build` and `xmake install` in the extension folder
 *
 * On Windows the configure step adds `-p windows -a x64`. Colors are
 * turned off so the output can be parsed for `[ 42%]` progress.
 *
 * @param request What to build
 * @return `true` if all three steps exit with 0, failures are logged with the step and exit code
 */
auto build(const BuildRequest& request) -> bool;

/**
 * @brief A string that changes whenever the SDK's engine does
 *
 * Made from the write times of the engine's import library and `xmake/tracy_defines.txt`. An extension
 * built against a different stamp gets a full rebuild: xmake only tracks the headers a file includes,
 * so a new engine library or a changed profiler define would otherwise leave stale objects behind.
 * @param sdk Engine SDK folder
 * @return The stamp, or empty if neither file exists
 */
auto engineStamp(const std::filesystem::path& sdk) -> std::string;

/**
 * @brief The xmake mode extensions must be built in to match the engine
 * @return `TOAST_BUILD_MODE` if the engine was built with it, else `debug` for `_DEBUG` builds and `releasedbg` otherwise
 */
[[nodiscard]]
auto engineBuildMode() -> std::string;

/**
 * @brief An owned handle to a loaded shared library, unloads on destruction
 *
 * Move-only.
 */
class Library {
public:
	/// An empty handle
	Library() = default;
	/// Calls unload()
	~Library();

	Library(const Library&) = delete;
	auto operator=(const Library&) -> Library& = delete;

	/**
	 * @brief Takes over `other`'s handle
	 * @param other Source; left empty
	 */
	Library(Library&& other) noexcept;
	/**
	 * @brief Unloads this library, then takes over `other`'s handle
	 * @param other Source; left empty
	 * @return `*this`
	 */
	auto operator=(Library&& other) noexcept -> Library&;

	/**
	 * @brief Copies a library and its neighbors into `shadow` and loads the copy
	 *
	 * Loading a copy leaves the original file unlocked on Windows, so xmake
	 * can overwrite it during a hot reload while the old version is still
	 * loaded. Every file in the library's folder is copied (DLL dependencies,
	 * the PDB), and on Windows the loader searches the copy's folder for
	 * dependencies.
	 *
	 * @param file   Built library
	 * @param shadow Folder to copy into, created if needed; the manager uses `<cache>/extensions/<id>/.loaded/<n>` with a counter
	 * that restarts at 1 each run, so old copies get overwritten rather than piling up forever
	 * @return The library, or nothing (logged) if the copy or the load fails
	 */
	static auto load(const std::filesystem::path& file, const std::filesystem::path& shadow) -> std::optional<Library>;

	/// @return The library's `toast_extension_entry()` result, or null if it doesn't export one
	[[nodiscard]]
	auto entry() const -> const ExtensionEntry*;

	/// Frees the library if one is loaded, anything still pointing into it is now dangling
	void unload();

	/// @return `true` while a library is loaded
	[[nodiscard]]
	auto loaded() const -> bool {
		return m_handle != nullptr;
	}

private:
	void* m_handle = nullptr;        ///< `HMODULE` or `dlopen` handle
	std::filesystem::path m_path;    ///< Path of the shadow copy that was loaded
};

/**
 * @brief Adds the platform's prefix and extension to a library name
 * @param name Bare name, e.g. `com_me_mygame`
 * @return `com_me_mygame.dll`, `libcom_me_mygame.so` or `libcom_me_mygame.dylib`
 */
[[nodiscard]]
auto libraryFileName(std::string_view name) -> std::string;

/**
 * @brief Lists the DLLs a library imports, by reading its PE import table
 *
 * Used to tell whether an extension really links against a dependency
 * that failed to load (then it can't load either) or only uses it at
 * runtime through services.
 *
 * @param library File to read
 * @return Lowercased file names, nothing if the file isn't a 64-bit PE, and always nothing on Linux and macOS
 * @platform{Windows}
 */
[[nodiscard]]
auto linkedLibraries(const std::filesystem::path& library) -> std::optional<std::vector<std::string>>;

}

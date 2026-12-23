/**
 * @file uri_handler.hpp
 * @author Xein
 * @date 22 May 2026
 * @brief `scheme://path` URIs that map to folders on disk, such as `project://` and `core://`
 *
 * The asset manager registers `config`, `project`, `artwork`, `cache`,
 * `saved` and `core` at startup. Each extension's asset folder is mounted
 * under `core://<extension name>/`.
 *
 * @code
 * auto path = toast::uri::resolve("project://levels/intro.toast");
 * auto uri  = toast::uri::fromPath(*path);    // "project://levels/intro.toast"
 * @endcode
 *
 * Schemes and mounts remember the module that registered them and go away
 * when that module unloads
 *
 * @ingroup api_util
 * @threadsafe
 */

#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/types.hpp>
#include <vector>

/// URI schemes and their folders
namespace toast::uri {

/// A URI split at `://`, both views point into the original string
struct Parts {
	std::string_view scheme;    ///< Text before `://`
	std::string_view path;      ///< Text after it
};

/**
 * @brief Splits @p uri at the first `://`
 * @param uri  Any text
 * @return The parts, or nullopt when there's no `://` or the scheme is empty
 */
[[nodiscard]]
TOAST_API auto split(std::string_view uri) noexcept -> std::optional<Parts>;

/// Maps the part after `scheme://` to a path, for schemes that aren't a plain folder
using Resolver = std::function<std::optional<std::filesystem::path>(std::string_view relative)>;

/**
 * @brief Registers (or replaces) a scheme backed by a folder
 * @param scheme  Name without `://`
 * @param root    Folder that `scheme://` points at
 */
TOAST_API void registerScheme(std::string_view scheme, std::filesystem::path root);

/**
 * @brief Registers (or replaces) a scheme backed by a function, such schemes are skipped by fromPath()
 * @param scheme    Name without `://`
 * @param resolver  Called outside the lock for every resolve
 */
TOAST_API void registerScheme(std::string_view scheme, Resolver resolver);

/**
 * @brief Removes a scheme, unknown names are ignored
 * @param scheme  Name
 */
TOAST_API void unregisterScheme(std::string_view scheme);

/**
 * @brief Returns whether a scheme is registered
 * @param scheme  Name
 * @return True if registered
 */
[[nodiscard]]
TOAST_API auto hasScheme(std::string_view scheme) -> bool;

/**
 * @brief Returns a folder scheme's root
 * @param scheme  Name
 * @return The folder, or empty for unknown or resolver schemes
 */
[[nodiscard]]
TOAST_API auto root(std::string_view scheme) -> std::filesystem::path;

/**
 * @brief Turns a URI into a path
 *
 * `core://name/rest` goes to the folder mounted as `name` if there is one,
 * otherwise to the `core` scheme's own root.
 *
 * @param uri  The URI
 * @return The path, or nullopt for a malformed URI or an unknown scheme
 */
[[nodiscard]]
TOAST_API auto resolve(std::string_view uri) -> std::optional<std::filesystem::path>;

/**
 * @brief Turns a path back into a URI, using the folder that contains it most closely
 * @param path  A path, ideally absolute
 * @return The URI with forward slashes, or nullopt when no scheme or mount contains it
 */
[[nodiscard]]
TOAST_API auto fromPath(const std::filesystem::path& path) -> std::optional<std::string>;

/**
 * @brief Mounts @p folder at `core://name/`, warns and replaces when the name is taken
 * @param name    Mount name, usually an extension name
 * @param folder  Folder to mount
 */
TOAST_API void mountCore(std::string_view name, std::filesystem::path folder);

/**
 * @brief Lists the current `core://` mounts
 * @return Name and folder pairs, sorted by name
 */
[[nodiscard]]
TOAST_API auto coreMounts() -> std::vector<std::pair<std::string, std::filesystem::path>>;

}

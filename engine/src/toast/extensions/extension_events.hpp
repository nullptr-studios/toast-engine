/**
 * @file extension_events.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @api TOAST_API
 * @brief Events the extension manager sends: build and reload progress, updates, missing types
 *
 * All of them are exposed to the editor (see extension_events.cpp and
 * `protos/extension_events.proto`); the editor's build overlay and extension
 * window are driven by them.
 *
 * @ingroup api_extensions
 */

#pragma once

#include <string>
#include <toast/events/event.hpp>
#include <toast/export.hpp>
#include <toast/types.hpp>
#include <utility>
#include <vector>

namespace event {

/// A dependency tracking a branch or `latest` has a newer commit than the lock, sent by ExtensionManager::checkUpdates()
struct ExtensionUpdateAvailable : Event<ExtensionUpdateAvailable> {
	std::string id;         ///< Manifest id
	std::string name;       ///< Display name
	std::string current;    ///< Commit checked out now
	std::string latest;     ///< Commit available
	std::string version;    ///< Requested version (`latest` or a branch)

	                        /**
													 * @brief Fills every field
													 * @param id      Manifest id
													 * @param name    Display name
													 * @param current Commit checked out now
													 * @param latest  Commit available
													 * @param version Requested version
													 */
	ExtensionUpdateAvailable(std::string id, std::string name, std::string current, std::string latest, std::string version)
	    : id(std::move(id)),
	      name(std::move(name)),
	      current(std::move(current)),
	      latest(std::move(latest)),
	      version(std::move(version)) { }
};

/**
 * @brief Progress of a build, reload, enable or disable
 *
 * A run starts with one `queued` event per extension that will build, then
 * one `queued` with an empty `extension` to mark the end of the list. After
 * that, events with an empty `extension` describe the whole run and events
 * with an id describe that extension. A run ends with `done` or `failed`
 * and an empty `extension`. Each build output line is forwarded as a
 * `build` message, so there are a lot of these during a build.
 *
 * The manager calls event::pollEvents() after each one so the editor sees
 * them while the main thread is busy building.
 */
struct ExtensionReloadProgress : Event<ExtensionReloadProgress> {
	/// Phase of the run, sent over the wire as its integer value
	enum class Stage : u8 {
		build,                  ///< Compiling with xmake
		unload,                 ///< Saving the world and unloading libraries
		load,                   ///< Loading libraries again
		restore,                ///< Rebuilding the world
		done,                   ///< Finished, everything worked
		failed,                 ///< Finished, but something didn't work; `message` says what
		queued,                 ///< Announces an extension that's about to build
	};

	std::string extension;    ///< Manifest id, or empty for the run as a whole
	Stage stage;              ///< Phase
	f32 fraction;             ///< Overall progress, 0 to 1
	std::string message;      ///< Human-readable line, often a raw xmake output line

	                          /**
														 * @brief Fills every field
														 * @param extension Manifest id or empty
														 * @param stage     Phase
														 * @param fraction  0 to 1
														 * @param message   Text to show
														 */
	ExtensionReloadProgress(std::string extension, Stage stage, f32 fraction, std::string message)
	    : extension(std::move(extension)),
	      stage(stage),
	      fraction(fraction),
	      message(std::move(message)) { }
};

/// A loaded tree has nodes whose type no loaded module provides, usually because an extension is off or failed to build
struct MissingNodeTypes : Event<MissingNodeTypes> {
	/// One missing type
	struct Missing {
		std::string type;              ///< Qualified type name from the prefab
		std::string extension;         ///< Extension that last provided it (from the reflection type index), or empty
		u32 count;                     ///< Nodes of that type in the tree
	};

	std::vector<Missing> missing;    ///< Every missing type

	                                 /// @param missing Every missing type
	explicit MissingNodeTypes(std::vector<Missing> missing) : missing(std::move(missing)) { }
};

/// The set of active extensions changed (after activateAll(), a recompile, enable or disable), no payload
struct ExtensionsChanged : Event<ExtensionsChanged> { };

/// Long startup work (opening a project, first builds) for the splash screen or the editor overlay
struct StartupProgress : Event<StartupProgress> {
	std::string title;                  ///< What's happening
	u64 finished;                       ///< Units done
	u64 total;                          ///< Units in all, 0 when unknown
	std::vector<std::string> active;    ///< What's in progress right now
	bool ended;                         ///< The work is over; hide the progress

	                                    /**
																			 * @brief Fills every field
																			 * @param title    What's happening
																			 * @param finished Units done
																			 * @param total    Units in all, 0 when unknown
																			 * @param active   What's in progress
																			 * @param ended    The work is over
																			 */
	StartupProgress(std::string title, u64 finished, u64 total, std::vector<std::string> active, bool ended)
	    : title(std::move(title)),
	      finished(finished),
	      total(total),
	      active(std::move(active)),
	      ended(ended) { }
};

}

/**
 * @file registry.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief The settings Registry
 * @ingroup api_settings
 */

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <toast/export.hpp>
#include <toast/settings/group.hpp>
#include <toast/settings/param.hpp>
#include <toast/types.hpp>
#include <unordered_set>
#include <vector>

namespace toast::params {

/// A group with unsaved changes in one layer, as returned by Registry::dirtyGroups()
struct DirtyEntry {
	GroupBase* group;    ///< The group owned elsewhere
	Layer layer;         ///< Layer::project or Layer::saved
};

/**
 * @brief Process-wide entry point to every param: lookup by path, queued writes, and the save and reload hooks
 *
 * A path is `<group>.<id>`, e.g. `time.scale` or `assets.hot_reload.enabled`.
 *
 * Writes never touch a field directly. request() and requestClear() queue
 * the change under a mutex from any thread; applyPending() applies the whole
 * queue on the main thread. The engine calls it once per frame from
 * Engine::tick(), right after `loadFreshGroups()` and before the console's
 * queued node work, so a change requested during frame N is visible from
 * the start of frame N+1.
 *
 * Saving and reloading go through handlers the engine installs at startup
 * (they call Files). Requests for them are flags that applyPending() acts on
 * after the queued values, so a save always sees this frame's writes.
 *
 * @code
 * auto& registry = toast::params::Registry::get();
 * registry.request("time.scale", toast::params::Value {toast::params::Scalar {0.5}});    // runtime only
 * registry.request("time.scale", toast::params::Value {toast::params::Scalar {0.5}}, toast::params::Layer::saved);
 * registry.requestSave();    // written at the next applyPending()
 * @endcode
 *
 * @see @ref manual_settings
 */
class TOAST_API Registry {
public:
	/**
	 * @brief Returns the process-wide registry
	 * @return The one Registry, created on first use
	 * @threadsafe
	 */
	static auto get() -> Registry&;

	/**
	 * @brief Returns every live group in construction order
	 * @threadsafe
	 * @return A copy of the list, so groups made or destroyed afterwards don't affect it
	 */
	[[nodiscard]]
	auto groups() const -> std::vector<GroupBase*>;

	/**
	 * @brief Finds a live group by name
	 * @param name  Group name
	 * @return The first group with that name, or null
	 * @threadsafe
	 */
	[[nodiscard]]
	auto findGroup(std::string_view name) const -> GroupBase*;

	/**
	 * @brief Finds a param by full path
	 * @param path  `<group>.<id>`, everything before the first dot is the group
	 * @return The param, or null
	 */
	[[nodiscard]]
	auto find(std::string_view path) const -> ParamBase*;

	/**
	 * @brief Queues a value for one layer of a param; applyPending() applies it
	 *
	 * Nothing is checked here. A missing path or a value the param doesn't
	 * take is reported as a warning when the queue is applied. A Layer::project
	 * write to a Kind::user param goes to Layer::saved instead. Writes to the
	 * project or saved layer mark the group dirty but don't save it; call
	 * requestSave() for that.
	 *
	 * @param path   `<group>.<id>`
	 * @param value  The new value
	 * @param layer  Layer to write, Layer::runtime lasts until a reload and is never saved
	 * @threadsafe
	 */
	void request(std::string path, Value value, Layer layer = Layer::runtime);

	/**
	 * @brief Queues clearing one layer of a param, so the next layer down (or the default) takes over
	 * @param path   `<group>.<id>`
	 * @param layer  Layer to clear
	 * @threadsafe
	 */
	void requestClear(std::string path, Layer layer);

	/**
	 * @brief Returns the newest queued value for a path that hasn't been applied yet
	 *
	 * The FFI and the console use this so a value you just set reads back
	 * right away, before the main thread gets to it.
	 *
	 * @param path  `<group>.<id>`, exactly as it was requested
	 * @return The value, or nothing if no write is pending (or the newest is a clear)
	 * @threadsafe
	 */
	[[nodiscard]]
	auto pendingValue(std::string_view path) const -> std::optional<Value>;

	/**
	 * @brief Applies every queued write, then runs pending restore, save and per-group save requests
	 * @return How many queued writes were applied
	 * @mainthread The engine calls it once per frame. Remembers the calling thread for waitForApply()
	 */
	auto applyPending() -> usize;

	/// @brief Installs the function requestSave() runs, the engine's saves every dirty group
	/// @param handler Called on the main thread
	void setSaveHandler(std::function<void()> handler);

	/**
	 * @brief Asks for every dirty group to be written at the next applyPending()
	 * @threadsafe
	 */
	void requestSave();

	/**
	 * @brief Installs the function requestSaveGroup() runs
	 * @param handler  Called on the main thread with a group name
	 */
	void setSaveGroupHandler(std::function<void(const std::string&)> handler);

	/**
	 * @brief Asks for one group's dirty layers to be written at the next applyPending()
	 * @param name  Group name
	 * @threadsafe
	 */
	void requestSaveGroup(std::string name);

	/// @brief Installs the function requestRestore() runs, the engine's calls Files::reload()
	/// @param handler Called on the main thread
	void setRestoreHandler(std::function<void()> handler);

	/**
	 * @brief Asks for every group to be re-read from disk at the next applyPending()
	 *
	 * Runtime values are dropped and unsaved edits to the project and saved
	 * layers are kept. The console's `restore` command calls this.
	 *
	 * @threadsafe
	 */
	void requestRestore();

	/// @brief Installs the function loadFreshGroups() runs, the engine's calls Files::loadFresh()
	/// @param handler Called on the main thread
	void setFreshHandler(std::function<void()> handler);

	/**
	 * @brief Loads the files of groups constructed since the last call, right now
	 *
	 * The engine calls this every frame and right after each extension's
	 * `init()`, so an extension's group has its saved values before its first tick.
	 *
	 * @mainthread
	 */
	void loadFreshGroups();

	/// @brief Records which folder a layer is read from, for display
	/// @param layer The layer
	/// @param path Folder path
	void setLayerPath(Layer layer, std::string path);

	/// @brief Returns the folder set with setLayerPath()
	/// @param layer The layer
	/// @return The path, or empty
	/// @threadsafe
	[[nodiscard]]
	auto layerPath(Layer layer) const -> std::string;

	/**
	 * @brief Blocks until one full applyPending() pass that started after this call has finished
	 *
	 * Called from the main thread itself it just runs applyPending() inline,
	 * since waiting would deadlock. Otherwise it sleeps in 1 ms steps.
	 *
	 * @param timeout  How long to wait at most
	 * @return False if the timeout ran out, e.g. because the engine isn't ticking
	 * @threadsafe
	 */
	auto waitForApply(std::chrono::milliseconds timeout) -> bool;

	/**
	 * @brief Picks the layer that editor edits (commit() and the FFI setters) write to
	 *
	 * Anything but Layer::project becomes Layer::saved. The engine sets
	 * Layer::project in the editor run mode and Layer::saved otherwise.
	 * Kind::user params ignore it and always go to Layer::saved.
	 *
	 * @param layer  Layer::project or Layer::saved
	 */
	void setAuthoringLayer(Layer layer);

	/// @brief Returns the layer editor edits go to
	/// @return What setAuthoringLayer() picked; Layer::saved before it's called
	[[nodiscard]]
	auto authoringLayer() const -> Layer {
		return m_authoring;
	}

	/**
	 * @brief Writes a value into the authoring layer right away, without the queue
	 *
	 * Kind::user params always go to Layer::saved. Marks the group dirty.
	 *
	 * @param param  The param
	 * @param value  The new value
	 * @return False if the param doesn't take @p value; nothing changes then
	 * @mainthread
	 */
	auto commit(ParamBase& param, Value value) -> bool;

	/**
	 * @brief Clears the runtime layer of every param, so the saved and project values come back
	 * @mainthread
	 */
	void clearRuntime();

	/// @brief Lists every group and layer with unsaved changes
	/// @return Project and saved layers only; runtime is never saved
	/// @mainthread
	[[nodiscard]]
	auto dirtyGroups() const -> std::vector<DirtyEntry>;

private:
	/// A queued write or clear
	struct Pending {
		std::string path;                            ///< `<group>.<id>`
		std::optional<Value> value;                  ///< New value, or nothing to clear the layer
		Layer layer;                                 ///< Target layer
	};

	mutable std::mutex m_mutex;                    ///< Guards the queue, handlers, save-group list and layer paths
	std::vector<Pending> m_pending;                ///< Writes waiting for applyPending()
	std::unordered_set<std::string> m_reported;    ///< Missing paths already warned about, so each warns once
	Layer m_authoring = Layer::saved;              ///< Layer for commit() and FFI writes
	std::function<void()> m_save_handler;          ///< Set by setSaveHandler()
	std::atomic<bool> m_save_requested {false};    ///< Set by requestSave(), consumed by applyPending()
	std::function<void(const std::string&)> m_save_group_handler;    ///< Set by setSaveGroupHandler()
	std::vector<std::string> m_save_groups;                          ///< Group names from requestSaveGroup()
	std::function<void()> m_restore_handler;                         ///< Set by setRestoreHandler()
	std::atomic<bool> m_restore_requested {false};                   ///< Set by requestRestore()
	std::function<void()> m_fresh_handler;                           ///< Set by setFreshHandler()
	std::array<std::string, k_layer_count> m_layer_paths;            ///< Folder per layer, for display
	std::atomic<uint64_t> m_passes_started {0};                      ///< applyPending() calls started
	std::atomic<uint64_t> m_passes_finished {0};                     ///< applyPending() calls finished
	std::atomic<std::thread::id> m_apply_thread;    ///< Thread of the last applyPending(), the main thread in practice
};

}

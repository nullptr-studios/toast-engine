/**
 * @file world.hpp
 * @author Xein
 * @date 18 May 2026
 * @brief World, the runtime node owner: scene root, global trees, cache, async loading and the tick schedule
 * @ingroup api_world
 */

#pragma once
#include "box.hpp"
#include "control_box.hpp"
#include "node.hpp"
#include "node_owner.hpp"
#include "tick_scheduler.hpp"
#include "world_events.hpp"

#include <atomic>
#include <compare>
#include <concepts>
#include <future>
#include <iterator>
#include <mutex>
#include <queue>
#include <stack>
#include <toast/assets/prefab.hpp>
#include <toast/events/listener.hpp>
#include <toast/log.hpp>
#include <toast/reflect/reflect.hpp>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>

namespace toast {

class Node;

/**
 * @brief The runtime node owner, there's exactly one, and the engine creates it at startup
 *
 * A world holds three kinds of trees:
 *
 * | Tree       | What it is                                                              | Ticks |
 * |------------|-------------------------------------------------------------------------|-------|
 * | root       | The current scene. Exactly one, or none.                                | yes   |
 * | global     | Trees that live beside the scene and survive root swaps (music, UI).    | yes   |
 * | cached     | Loaded, initialized trees parked off-stage, ready to swap in instantly. | no    |
 *
 * Loading is asynchronous: loadNode() builds the prefab and runs `init()` on a `std::async` thread, then queues the
 * tree. The next tick() moves it into the cache, and if there's no root yet, makes it the root. Moving trees between
 * root, global and cache runs `begin`/`end` and `onEnable`/`onDisable` as needed and recomputes the tick schedule.
 *
 * Most of the API is static and forwards to the single instance. The class isn't exported (`World` has no
 * `TOAST_API`), so code outside the engine library drives it through the world events instead: `event::LoadNode`,
 * `event::SetWorldRoot`, `event::CacheNode`, `event::DestroyNode`, `event::MakeNodeGlobal` and `event::AttachNode`.
 * They're queued and handled on the main thread at the next `event::pollEvents()`, early in the frame.
 *
 * Destroying is two-step on purpose: destroyNode() runs `destroy()` and queues the node; the memory is freed at the
 * start of the next tick(), on the main thread, when no tick is running. Only cached trees can be destroyed, so to
 * remove the current scene you cache it first.
 *
 * @code
 * // swap scenes from an extension: park the old scene, free it, load the next one.
 * // With no root left, the first tree that finishes loading becomes the root.
 * toast::Box<toast::Node> old_root = find("world");
 * event::send<event::CacheNode>(*old_root);
 * event::send<event::DestroyNode>(*old_root);
 * event::send<event::LoadNodeByURI>(std::string("assets://levels/level_2"));
 * @endcode
 *
 * @mainthread Except loadNode(), which you can call from anywhere.
 * @see @ref manual_nodes, @ref manual_ticking
 */
class World final : public INodeOwner {
public:
	/**
	 * @brief Becomes the global instance and subscribes to the world events
	 *
	 * Creating a second World silently replaces the instance the static functions use. Don't.
	 */
	World();
	/**
	 * @brief Waits for running loads, then destroys the root and global trees
	 *
	 * Cached trees aren't destroyed here; their control blocks go to the orphan graveyard with the owner
	 */
	~World() override;

	/**
	 * @brief Returns `"World"`
	 * @return The owner name
	 */
	auto name() -> std::string override { return "World"; }

	/**
	 * @brief Runs the frame start: frees destroyed nodes, adopts finished loads and spawns, runs early_tick, syncs
	 * transforms, runs tick
	 * @mainthread
	 */
	void tick() override;
	/**
	 * @brief Runs one fixed step of fixed_tick, in waves unless `time.fixed.parallel` is off
	 * @mainthread
	 */
	void fixedTick() override;
	/**
	 * @brief Runs late_fixed_tick, then late_tick; called once per frame, after all fixed steps
	 * @mainthread
	 */
	void lateTick() override;

	/**
	 * @brief Returns true: every world node renders, takes input and ticks gameplay
	 * @return True
	 */
	[[nodiscard]]
	auto participatesIn(NodeOwnerParticipation /*use*/) const noexcept -> bool override {
		return true;
	}

	/**
	 * @brief Returns whether the World is running a game
	 *
	 * The default, `!isEditing()`, is always true for the World. The editor keeps an empty World next
	 * to its workspaces, though, and the engine only polls for changed asset files while no owner
	 * advances, so that answer turned hot reload off for the whole editor session.
	 *
	 * @return True while the World holds a scene or a global tree
	 */
	[[nodiscard]]
	auto isAdvancing() noexcept -> bool override;

	/**
	 * @brief Adds a scheduling edge, takes effect at the next graph recompute
	 * @param from Runs first
	 * @param to   Runs after
	 * @threadsafe
	 */
	void registerDependency(Node& from, Node& to) override;
	/**
	 * @brief Removes a scheduling edge, takes effect at the next graph recompute
	 * @param from Ran first
	 * @param to   Ran after
	 * @threadsafe
	 */
	void unregisterDependency(Node& from, Node& to) override;

	/// Flags the schedule for a rebuild at the start of the next tick(), thread-safe
	void scheduleChanged() noexcept override;
	/**
	 * @brief Records a Lua interaction; wave plans pick it up on the next frame
	 * @param first  One node
	 * @param second The other
	 * @threadsafe
	 */
	void registerInteraction(Node& first, Node& second) override;

	/**
	 * @brief Loads a prefab as a new tree, asynchronously
	 *
	 * The prefab is built and `init()` runs on a background thread. On a later tick() the tree lands in the cache, and
	 * becomes the root if the world has none. Errors (missing asset, bad prefab) are logged and the load is dropped.
	 *
	 * @param uid The prefab asset
	 * @threadsafe
	 */
	static void loadNode(UID uid);

	/**
	 * @brief Loads a prefab by URI, logs a warning and does nothing when the URI doesn't resolve
	 * @param uri Asset URI
	 * @threadsafe
	 */
	static void loadNode(std::string_view uri);

	/**
	 * @brief Implements Node::find(std::string_view), see there for the query syntax
	 * @param origin The node the query is relative to
	 * @param query  The name path
	 * @return The first match, or an empty Box
	 */
	auto findFrom(const Node& origin, std::string_view query) -> Box<Node> override;
	/**
	 * @brief Implements Node::find(const UID&): searches the origin's prefab instance, not entering nested ones
	 * @param origin The node whose instance is searched
	 * @param uid    The UID
	 * @return The node, or an empty Box
	 */
	auto findFrom(const Node& origin, const UID& uid) -> Box<Node> override;
	/**
	 * @brief Implements Node::search()
	 * @param origin The node the query is relative to
	 * @param query  The name path
	 * @return All matches in depth-first order
	 */
	auto searchFrom(const Node& origin, std::string_view query) -> std::vector<Box<Node>> override;

	/**
	 * @brief Makes a cached or global tree the scene root
	 *
	 * The old root, if any, takes the new root's place: back in the cache (with `end()` and `onDisable()`) when the
	 * new root came from the cache, or into the global list when it came from there. The new root then gets `begin()`
	 * and `onEnable()`, and `event::SceneChanged` and `event::HierarchyChanged` are sent.
	 *
	 * @param node A tree root (NodeType::root) in the `cached` or `global` state
	 * @return The previous root, or an empty Box (also on failure, which logs a warning)
	 * @mainthread
	 */
	static auto setRoot(Node& node) -> Box<Node>;

	/**
	 * @brief Takes a tree out of the scene (or the global list, or its parent) and parks it in the cache
	 *
	 * Runs `onDisable()` and `end()` over it. A child node becomes its own cached tree. Caching the root leaves the
	 * world without one until setRoot() or the next load.
	 *
	 * @param node The node to cache
	 * @return The node's Box, or an empty Box if it was already cached, loading or dying
	 * @mainthread
	 */
	static auto cacheNode(Node& node) -> Box<Node>;

	/**
	 * @brief Runs `destroy()` over a cached tree and frees it at the start of the next tick()
	 *
	 * Refuses (with a warning) anything that isn't in the cache. Boxes to the tree's nodes go empty when the memory is
	 * freed, not when this returns.
	 *
	 * @param node The root of a cached tree
	 * @mainthread
	 */
	static void destroyNode(Node& node);

	/**
	 * @brief Returns the current scene root
	 * @return The root, or an empty Box when there's no scene or no world
	 * @threadsafe
	 */
	[[nodiscard]]
	static auto root() -> Box<Node>;

	/**
	 * @brief Finds a cached tree by its root's name
	 * @param name The name to look for
	 * @return The first cached root with that name, or an empty Box
	 * @threadsafe
	 */
	[[nodiscard]]
	static auto findCached(std::string_view name) -> Box<Node>;

	/**
	 * @brief Returns the tick schedule as a Graphviz `dot` graph, one cluster per phase and wave
	 *
	 * Exported on its own, unlike the rest of World, so an extension can dump the schedule while debugging.
	 * @return The dot source
	 */
	[[nodiscard]]
	TOAST_API static auto graphviz() -> std::string;

	/**
	 * @brief Refreshes the NodeInfo of every node in the root and cached trees after a module reload
	 *
	 * Global trees aren't visited; INodeOwner::refreshNodeInfos() covers every node
	 */
	static void hotReload();

	/**
	 * @brief Recomputes the tick schedule after a script changed, since a script can add or remove tick functions
	 * @param script_uid The script (unused; every node is rescheduled)
	 */
	static void hotReloadScripts(toast::UID script_uid);

	/**
	 * @brief Instance version of graphviz()
	 *
	 * Edges are drawn between scheduled nodes, following paths through nodes that aren't scheduled in that phase
	 *
	 * @return The dot source
	 */
	[[nodiscard]]
	auto dependencyGraphGraphviz() const -> std::string;

private:
	/// The world the static functions forward to; the last one constructed
	inline static World* instance = nullptr;

	/// Collects every live, non-dying node and rebuilds the tick schedule from the dependency graph
	void computeDependencyGraph();

	/**
	 * @brief setRoot() implementation
	 * @param node The new root
	 * @return The old root
	 */
	auto swapRoot(Node& node) -> Box<Node>;

	/**
	 * @brief cacheNode() implementation
	 * @param node The node to cache
	 * @return The node, or an empty Box on failure
	 */
	auto moveToCached(Node& node) -> Box<Node>;

	/**
	 * @brief Moves a cached tree into the global list and starts it (`begin`, `onEnable`)
	 *
	 * Reached through `event::MakeNodeGlobal`. Only cached tree roots qualify.
	 *
	 * @param node The cached root
	 * @return The node, or an empty Box on failure
	 */
	auto moveToGlobal(Node& node) -> Box<Node>;

	/**
	 * @brief Reparents a node under a node of the scene
	 *
	 * Works for scene children, cached trees and global trees. A node coming from the cache gets `begin()` and
	 * `onEnable()`; one that was already live doesn't get its lifecycle replayed. Reached through
	 * `event::AttachNode`.
	 *
	 * Moved Node3Ds switch to their new transform parent and keep their world pose (see
	 * INodeOwner::refreshTransformParents()).
	 *
	 * @param node   The node to move
	 * @param parent The new parent; must be in the `root` state
	 * @return The node, or an empty Box on failure
	 */
	auto moveToChild(Node& node, Node& parent) -> Box<Node>;

	/**
	 * @brief Unlinks a node from its parent under the tree write lock, then refreshes its transform parent
	 * @param node The node
	 */
	void detachFromParent(Node& node);

	/// Moves finished async loads into the cache, and makes the first one the root if there's none
	void drainLoadQueue();

	/// Frees every node queued by destroyNode() and scrubs them from the dependency graph, then reaps control blocks
	void drainDestroyQueue();

	/// Attaches finished async spawns to their parents, dropping those whose parent died meanwhile
	void drainSpawnQueue();

	/**
	 * @brief Instantiates a prefab on a background thread and attaches it under `parent` on a later tick()
	 *
	 * Not exposed yet; Node::spawn() is the synchronous path that gameplay uses today
	 *
	 * @param prefab The prefab asset
	 * @param parent Where to attach the instance
	 */
	static void spawn(UID prefab, Node& parent);

	/**
	 * @brief Finds a node by UID, depth-first, not entering nested prefab instances below `scope`
	 * @param uid   The UID
	 * @param scope Where to start; null means the scene root
	 * @return The node, or an empty Box
	 */
	[[nodiscard]]
	static auto findNode(const UID& uid, Node* scope = nullptr) -> Box<Node>;

	/**
	 * @brief Finds a node by a `/`-separated path of instance-root UIDs, as produced by uidPath()
	 * @param path For example `"123/456"`: instance 456 inside instance 123 in the scene
	 * @return The node, or an empty Box
	 */
	[[nodiscard]]
	static auto findNode(std::string_view path) -> Box<Node>;

	/**
	 * @brief Builds the UID path of a node: the UIDs of every instance root from the scene root down to it
	 * @param node The node
	 * @return The path, unique in the scene even when prefab UIDs repeat
	 */
	[[nodiscard]]
	static auto uidPath(const Node& node) -> std::string;

	/// Async load bookkeeping
	struct {
		event::Listener listener;                                    ///< Subscriptions to the world events
		std::mutex load_mutex;                                       ///< Guards load_futures, spawn_queue and Trees::load_queue
		std::vector<std::future<void>> load_futures;                 ///< Running loads; finished ones are pruned on each new load
		std::vector<std::pair<Box<Node>, Box<Node>>> spawn_queue;    ///< Finished async spawns: (instance, parent)
	} m;                                                           ///< Async load bookkeeping

	                                                               /// The world's trees, changes are made under the tree write lock
	struct Trees {
		Box<Node> root;                          ///< The scene, or empty
		std::vector<Box<Node>> global;           ///< Global trees, ticking beside the scene
		std::vector<Box<Node>> cached;           ///< Initialized trees parked off-stage
		std::vector<Box<Node>> load_queue;       ///< Finished loads waiting for drainLoadQueue(), guarded by load_mutex
		std::vector<Box<Node>> destroy_queue;    ///< Trees destroyed this frame, freed at the start of the next tick
	} trees;                                   ///< The world's trees

	                                           // ...

	/// The scheduler's edge storage
	using DependencyGraph = TickScheduler::DependencyGraph;
	/// Builds and runs the wave schedule
	TickScheduler m_scheduler;
	/// Set when a runtime spawn or a dependency change made the schedule stale; tick() rebuilds it
	std::atomic<bool> m_schedule_dirty = false;
};

}

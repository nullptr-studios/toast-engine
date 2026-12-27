/**
 * @file node_owner.hpp
 * @author Xein
 * @date 11 Jun 2026
 * @brief The base of everything that allocates and owns nodes
 * @ingroup api_world
 */

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <span>
#include <string_view>
#include <toast/assets/prefab.hpp>
#include <toast/export.hpp>
#include <toast/lock_profiling.hpp>
#include <toast/run_mode.hpp>
#include <toast/types.hpp>
#include <toast/uid.hpp>
#include <toast/world/box.hpp>
#include <unordered_set>
#include <vector>

namespace scripting {
/// Resolves a node reference written in a prefab (a UID as text) to a node of the tree being built
using NodeResolver = std::function<toast::Box<toast::Node>(std::string_view)>;
}

namespace toast {

/// What a caller wants to do with a node; see Node::participatesIn()
enum class NodeOwnerParticipation : u8 {
	render,           ///< Draw it
	runtime_input,    ///< Feed it gameplay input
	gameplay_tick,    ///< Run its gameplay logic
};

/**
 * @brief Base class for anything that allocates nodes and owns their memory
 *
 * At runtime there's one owner, the World. The editor adds its own (an edit workspace and a play workspace per open
 * prefab), each with an independent tree, schedule and lock. Every node points back at its owner, and every
 * tree-wide operation (find, dependencies, runtime spawning) goes through it.
 *
 * The owner holds the nodes' control blocks in a hash set guarded by `nodes_mutex`, and the tree structure (parent
 * and child links) is guarded by a separate shared mutex that TreeReadLock and TreeWriteLock take.
 *
 * Register owners with owners::add(); the engine then calls tick(), fixedTick() and lateTick() every frame.
 *
 * @see @ref manual_nodes
 */
class TOAST_API INodeOwner {
public:
	INodeOwner();

	/**
	 * @brief Detaches the owner from every node it still has
	 *
	 * Nodes are muted and lose their owner pointer. Control blocks that still have Box references move to a global
	 * graveyard so those Boxes keep reporting `exists() == false` safely. Derived owners must destroy their trees in
	 * their own destructor; this one doesn't free nodes.
	 */
	virtual ~INodeOwner();

	/**
	 * @brief Returns a label for logs and tools
	 * @return The owner's name, for example `"World"`
	 */
	virtual auto name() -> std::string = 0;

	/// Runs the per-frame part of the owner: queues, early_tick, transform sync, tick, called by the engine
	virtual void tick() = 0;

	/// Runs one fixed step, called by the engine's accumulator
	virtual void fixedTick() { }

	/// Runs the end-of-frame phases, called once per frame at the end
	virtual void lateTick() { }

	/**
	 * @brief Returns whether this owner's nodes should be drawn, get input or tick gameplay
	 * @param use The kind of participation
	 * @return True when the owner's nodes take part
	 */
	[[nodiscard]]
	virtual auto participatesIn(NodeOwnerParticipation use) const noexcept -> bool = 0;

	/**
	 * @brief Returns whether node listeners under this owner should receive events
	 * @return True by default; editor workspaces return false while editing
	 */
	[[nodiscard]]
	virtual auto receivesEvents() const noexcept -> bool {
		return true;
	}

	/// Re-applies receivesEvents() to every node listener, call it when that answer changes
	void syncListenerState() noexcept;

	/**
	 * @brief Returns whether the owner is an editor workspace in edit mode
	 * @return False for the World
	 */
	[[nodiscard]]
	virtual auto isEditing() noexcept -> bool {
		return false;
	}

	/**
	 * @brief Returns whether this owner's tree is being edited, played or simulated
	 *
	 * Unlike isEditing(), this stays the same for the owner's whole life, so
	 * `begin` sees the same answer as `tick`. A paused play workspace is still
	 * `play`.
	 *
	 * @return PlayMode::play for the World, editor workspaces override it
	 * @threadsafe
	 */
	[[nodiscard]]
	virtual auto playMode() const noexcept -> PlayMode {
		return PlayMode::play;
	}

	/**
	 * @brief Returns whether game time moves forward in this owner
	 * @return `!isEditing()` by default
	 */
	[[nodiscard]]
	virtual auto isAdvancing() noexcept -> bool {
		return !isEditing();
	}

	/**
	 * @brief Returns the shared mutex that guards parent and child links
	 *
	 * Take it through TreeReadLock or TreeWriteLock, not directly, so the one-lock-per-thread check runs
	 *
	 * @return The mutex
	 */
	[[nodiscard]]
	auto treeMutex() const noexcept -> TOAST_SHARED_LOCKABLE_BASE(std::shared_mutex) & {
		return m_tree_mutex;
	}

	/**
	 * @brief Records that `to` must tick after `from`
	 * @param from The node that runs first
	 * @param to   The node that waits
	 * @see Node::addDependsOn()
	 */
	virtual void registerDependency(Node& from, Node& to) = 0;
	/**
	 * @brief Removes an edge added by registerDependency()
	 * @param from The node that ran first
	 * @param to   The node that waited
	 */
	virtual void unregisterDependency(Node& from, Node& to) = 0;

	/**
	 * @brief Records that two nodes (`first`, `second`) touch each other's Lua, the default ignores it
	 * @see Node::interactsWith()
	 */
	virtual void registerInteraction(Node& /*first*/, Node& /*second*/) { }

	/**
	 * @brief Tells the owner its tick schedule is out of date: a node was spawned at runtime
	 *
	 * Called by requestRuntimeCreate() and requestRuntimeSpawn(), possibly from several threads at
	 * once, so implementations only set a flag and rebuild the schedule at their next safe point
	 * (before the next frame's first phase). Owners that don't tick ignore it.
	 */
	virtual void scheduleChanged() noexcept { }

	/**
	 * @brief Hook called when a node's own enabled flag flips, the default does nothing
	 * @param node The node
	 */
	virtual void nodeEnabledChanged(Node& node) noexcept { (void)node; }

	/**
	 * @brief Implements Node::find(std::string_view)
	 * @param origin The node the query is relative to
	 * @param query  The name path
	 * @return The first match, or an empty Box
	 */
	virtual auto findFrom(const Node& origin, std::string_view query) -> Box<Node> = 0;
	/**
	 * @brief Implements Node::find(const UID&)
	 * @param origin The node whose instance is searched
	 * @param uid    The UID
	 * @return The node, or an empty Box
	 */
	virtual auto findFrom(const Node& origin, const UID& uid) -> Box<Node> = 0;
	/**
	 * @brief Implements Node::search()
	 * @param origin The node the query is relative to
	 * @param query  The name path
	 * @return All matches
	 */
	virtual auto searchFrom(const Node& origin, std::string_view query) -> std::vector<Box<Node>> = 0;

	/**
	 * @brief Implements Node::create(): allocates a child, links it and runs init, begin and onEnable
	 *
	 * Thread-safe with respect to the tree (linking takes the write lock). The node is scheduled for ticks at the next
	 * dependency graph recompute.
	 *
	 * @param parent The new node's parent
	 * @param type   Reflected type name
	 * @return The new node
	 */
	auto requestRuntimeCreate(Node& parent, std::string_view type) -> Box<Node>;
	/**
	 * @brief Implements Node::spawn(UID): instantiates a prefab under `parent` on the calling thread
	 * @param parent The instance's parent
	 * @param uid    The prefab asset
	 * @return The instance root, or an empty Box if the prefab didn't load
	 */
	auto requestRuntimeSpawn(Node& parent, UID uid) -> Box<Node>;
	/**
	 * @brief Implements Node::spawn(std::string_view) by resolving the URI first
	 * @param parent The instance's parent
	 * @param uri    Asset URI of the prefab
	 * @return The instance root, or an empty Box
	 */
	auto requestRuntimeSpawn(Node& parent, std::string_view) -> Box<Node>;

	/**
	 * @brief Calls Node::reloadScripts() on every node that uses a script
	 *
	 * Only does anything while isEditing(); a running game keeps its old script until it restarts
	 *
	 * @param script_uid The script asset that changed
	 * @mainthread
	 */
	void reloadScriptsUsing(UID script_uid) noexcept;
	/**
	 * @brief Lists every live node, for the debugger
	 * @param add Receives the node's UID, the prefab whose file declares it (0 if none) and its names from the root
	 */
	void describeNodes(const std::function<void(UID uid, UID prefab, std::string path)>& add) noexcept;
	/// Re-resolves every node's NodeInfo after a module reload
	void refreshNodeInfos() noexcept;
	/**
	 * @brief Re-assigns every reflected asset handle field that points at an asset, so it picks up a reloaded copy
	 *
	 * Each affected field gets onReflectedFieldChanged()
	 *
	 * @param asset_uid The asset that was reloaded
	 */
	void rebindAssetHandles(UID asset_uid) noexcept;
	/**
	 * @brief Frees graveyard control blocks whose last Box is gone, the engine calls it once per frame
	 * @threadsafe
	 */
	static void reapOrphanedControlBoxes() noexcept;

	/// State threaded through a recursive prefab instantiation
	struct InstantiateContext {
		std::vector<u64> asset_chain;    ///< Prefab UIDs currently being expanded, outermost first; used to catch cycles
		std::function<assets::Handle<assets::Prefab>(toast::UID)> resolver;    ///< Loads a nested prefab by UID
		u64 script_group = 0;    ///< Script placement group for the prefab being expanded
		bool nested = false;     ///< True while expanding a prefab inside another one
	};

protected:
	/**
	 * @brief Returns the prefab this owner is editing, so a workspace can't instance a prefab into itself
	 * @return The prefab UID, or 0 for the World
	 */
	[[nodiscard]]
	virtual auto owningPrefabUid() const -> UID {
		return {0};
	}

	/**
	 * @brief Fills the cycle-detection chain with the owner's prefab and every instance root above `parent`
	 * @param context The context to fill
	 * @param parent  Where the new instance will be attached, or null
	 */
	void seedPrefabContext(InstantiateContext& context, const Node* parent = nullptr) const;

	/// A find() or search() query split into where it starts and the names to walk
	struct NodeQuery {
		/// Where the walk starts, chosen by the query's first segment
		enum class Root : u8 {
			self,                                    ///< No keyword: the node the query was called on
			tree_root,                               ///< `root`: the top of the caller's tree
			scene_root,                              ///< `world`: the owner's scene root
			global                                   ///< `global`: every global tree
		};
		Root root = Root::self;                    ///< Starting point
		std::vector<std::string_view> segments;    ///< Names after the keyword, empty segments removed
		bool valid = true;                         ///< False for an empty query or a scheme other than `node://`
	};

	/**
	 * @brief Splits a node query into its root keyword and name segments
	 *
	 * Strips an optional `node://` prefix, drops empty segments (so `"a//b"` is `"a/b"`), and treats a leading `root`,
	 * `world` or `global` as the starting point. Every owner parses queries this way, so a path means the same thing
	 * in the World and in an editor workspace. The views point into `query`.
	 *
	 * @param query The query
	 * @return The parsed query; `valid` is false for an empty query or another URI scheme
	 */
	[[nodiscard]]
	static auto parseNodeQuery(std::string_view query) -> NodeQuery;

	/**
	 * @brief Resolves a name path the way Node::find() does
	 *
	 * Each segment is searched depth first anywhere below the previous match (crossing prefab instances), starting at
	 * each origin in turn; the first origin where the whole path resolves wins. The caller holds the tree read lock.
	 *
	 * @param origins  Where the walk may start
	 * @param segments The names, outermost first; must not be empty
	 * @return The first match, or an empty Box
	 */
	[[nodiscard]]
	static auto findPath(std::span<Node* const> origins, std::span<const std::string_view> segments) -> Box<Node>;

	/**
	 * @brief Collects matches for a name path the way Node::search() does
	 *
	 * Every segment but the last narrows the scope to its first match without entering nested prefab instances; the
	 * last segment collects every match below that scope, crossing instances. The caller holds the tree read lock.
	 *
	 * @param origins  Where the walk may start; each contributes its matches
	 * @param segments The names, outermost first; must not be empty
	 * @param out      Receives the matches
	 */
	static void searchPath(std::span<Node* const> origins, std::span<const std::string_view> segments, std::vector<Box<Node>>& out);

	/**
	 * @brief Recomputes the world transform of every Node3D under `root`, parents first
	 *
	 * The World calls it between early_tick and tick. It doesn't take the tree lock; it runs on the main thread when
	 * no ticks are running.
	 *
	 * @param root The tree to walk
	 */
	static void updateTransforms(Node& root);

	/**
	 * @brief Points every Node3D affected by a reparent at its new transform parent
	 *
	 * Call it after `moved` got a new parent, or lost its parent, and before the schedule is recomputed. It refreshes
	 * `moved` if it's a Node3D, otherwise the first Node3D down each branch below it; deeper nodes follow a parent
	 * inside the moved subtree, which didn't change. The refreshed nodes keep their local values, so their world pose
	 * follows the new parent on the next sync.
	 *
	 * Main thread only, outside any tree lock.
	 *
	 * @param moved The node that was reparented
	 */
	static void refreshTransformParents(Node& moved);

	/**
	 * @brief Gives a node a new random UID
	 * @param node The node
	 */
	static void generateUid(Node& node);

	/**
	 * @brief Drops everything up to the last `::` of a type name
	 * @param type For example `"toast::Node3D"`
	 * @return For example `"Node3D"`
	 */
	static auto stripNamespace(std::string_view type) -> std::string_view;

	/**
	 * @brief Returns `base`, or `base 2`, `base 3`, ... if a child of `parent` already has the name
	 *
	 * A trailing number on `base` is continued from: `"Crate 4"` becomes `"Crate 5"`
	 *
	 * @param parent The node whose children are checked
	 * @param base   The wanted name
	 * @return A name no current child uses
	 */
	static auto uniqueChildName(const Node& parent, std::string_view base) -> std::string;

	/**
	 * @brief Allocates a node of a reflected type and registers its control block
	 *
	 * An unknown type falls back to `toast::Node`. The node has no UID, name, parent or state yet
	 *
	 * @param type Reflected type name
	 * @return The new node
	 * @threadsafe
	 */
	auto nodeAllocation(std::string_view type = "toast::Node") noexcept -> Box<Node>;

	/**
	 * @brief Allocates a node from a prefab chunk: type, name, fields and scripts
	 *
	 * Nodes whose type isn't loaded keep the chunk for saving and are reported as missing
	 *
	 * @param node_data     The serialized node
	 * @param script_group  Script placement group
	 * @param build_scripts False to defer building the script runtime (buildLeaves() does it in parallel)
	 * @return The new node
	 * @threadsafe
	 */
	auto nodeAllocation(const assets::Prefab::BasicNode& node_data, u64 script_group = 0, bool build_scripts = true) noexcept
	    -> Box<Node>;

	/**
	 * @brief Allocates the plain (non-instance) nodes of a prefab on the thread pool and builds their scripts
	 *
	 * Two passes: allocate and deserialize every leaf in parallel, then build script runtimes grouped by interpreter
	 * so each interpreter is only used by one thread. Both passes run `load` on each node.
	 *
	 * @param file       The prefab
	 * @param group      Script placement group
	 * @param leaf_slots Indices into `file->nodes` to build
	 * @param slots      Output, indexed like `file->nodes`
	 */
	void buildLeaves(
	    const assets::Handle<assets::Prefab>& file, u64 group, const std::vector<usize>& leaf_slots, std::vector<Box<Node>>& slots
	);

	/**
	 * @brief Links deserialized nodes into a tree and resolves everything that refers to other nodes
	 *
	 * Parents come from each chunk's `m_parent` UID, then Lua variable overrides, node reference fields and signal
	 * connections are resolved against the prefab's UIDs. The single parentless node becomes the root.
	 *
	 * @param built_nodes Nodes indexed like `file->nodes`
	 * @param file        The prefab they came from
	 * @return The root, or an empty Box if the prefab has no parentless node
	 */
	auto buildTree(std::vector<Box<Node>>&& built_nodes, const assets::Handle<assets::Prefab>& file) -> Box<Node>;

	/**
	 * @brief Builds a whole prefab, nested instances included, and runs `load` on every node
	 *
	 * Doesn't run `init` and doesn't attach the tree anywhere; callers do that
	 *
	 * @param file The prefab
	 * @param ctx  Cycle detection chain and resolver
	 * @return The root of the new tree, or an empty Box
	 */
	auto instantiate(const assets::Handle<assets::Prefab>& file, InstantiateContext& ctx) -> Box<Node>;

	/**
	 * @brief Applies a chunk's name and field values to a node
	 *
	 * The chunk name is stored in snake case and turned back into spaces here
	 *
	 * @param node The node
	 * @param data The chunk
	 */
	void applyFields(Node& node, const assets::Prefab::BasicNode& data);
	/**
	 * @brief Writes every reflected field the chunk has a value for
	 *
	 * Skips `m_source_prefab`, ReadOnly and NoSerialize fields. Also snaps Node3D scales within 0.001 of a whole
	 * number to it, because editor drags leave values like 1.00013.
	 *
	 * @param node The node
	 * @param data The chunk
	 */
	void applyFieldValues(Node& node, const assets::Prefab::BasicNode& data);
	/**
	 * @brief Applies an instance's overrides to nodes inside the nested prefab
	 * @param instance_root The root of the nested instance
	 * @param chunk         The instance chunk in the outer prefab, holding the overrides
	 */
	void applyInteriorOverrides(Node& instance_root, const assets::Prefab::BasicNode& chunk);

	/**
	 * @brief Writes the prefab's overrides of exported script variables
	 *
	 * Paths are `"<instance>:<variable>"`. Variables the script no longer declares are skipped quietly.
	 *
	 * @param node      The node
	 * @param data      The chunk
	 * @param find_node Resolves node references stored in the overrides
	 */
	void applyLuaOverrides(Node& node, const assets::Prefab::BasicNode& data, const scripting::NodeResolver& find_node);

	/**
	 * @brief Marks a control block dead after its node was deleted, the block is freed later by reapTombstones()
	 * @param control The block
	 */
	void releaseNode(_detail::ControlBox& control) noexcept;

	/// Frees control blocks whose node is gone and that no Box references
	void reapTombstones() noexcept;

	/**
	 * @brief Calls `fn` with every control block, live or dead; hold `nodes_mutex` while calling it
	 * @tparam Fn Callable taking `const _detail::ControlBox&`
	 * @param fn  The callback
	 */
	template<typename Fn>
	void forEachNode(Fn&& fn) const {
		for (const auto& cb : nodes) {
			fn(cb);
		}
	}

	/// Guards `nodes`
	std::mutex nodes_mutex;
	/// Number of dead control blocks waiting for reapTombstones()
	usize tombstones = 0;

private:
	/// Guards parent and child links of every node this owner has
	mutable TOAST_SHARED_LOCKABLE(std::shared_mutex, m_tree_mutex, "Node tree");
	/// One control block per node ever allocated and not yet reaped, stored by value, so addresses are stable
	std::unordered_set<_detail::ControlBox> nodes;
};

}

/**
 * @file node.hpp
 * @author Dante Harper & Xein
 * @date 29 Apr 2026
 * @brief The base class of everything that lives in a world
 * @ingroup api_world
 *
 * Every object in a Toast Engine scene is a Node or something derived from it. A node has a name, a UID, a parent, a list
 * of children, a set of Lua scripts and a reflected type (NodeInfo) that tells the engine which lifecycle and tick
 * functions it has. You never hold a `Node*` for long; you hold a Box<Node>, which notices when the node dies.
 *
 * @see @ref manual_nodes, @ref manual_node_choice, @ref manual_ticking
 */

#pragma once

#include <toast/types.hpp>
#define NODEFILE
#include "box.hpp"
#include "control_box.hpp"

#include <list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <toast/assets/prefab.hpp>
#include <toast/engine_defs.hpp>
#include <toast/events/listener.hpp>
#include <toast/events/signals.hpp>
#include <toast/export.hpp>
#include <toast/log.hpp>
#include <toast/reflect/reflect_node.hpp>
#include <toast/uid.hpp>
#include <toast/world/node_owner.hpp>

namespace assets {
class Script;
}

namespace scripting {
class ScriptRuntime;
}

namespace toast {
class INodeOwner;

namespace _detail {
struct NodeCluster;
}

/**
 * @brief Which of the world's trees a node currently sits in
 *
 * The state is shared by a whole subtree: World::changeNodeState() pushes it down to every child. Only nodes in
 * `root` or `global` get scheduled for ticks, and only they can create or spawn children at runtime.
 */
enum class NodeState : u8 {
	null,       ///< Just allocated, not part of any tree yet
	root,       ///< Part of the active scene under World::root(), ticks
	cached,     ///< Loaded and initialized but parked off-stage, doesn't tick, the only state World::destroyNode() accepts
	global,     ///< A tree that lives next to the scene and survives root swaps, ticks
	loading,    ///< Deserialized and past `load`, still being built on a loader thread
	destroy,    ///< `destroy` already ran; the node is queued and gets freed at the start of the next World::tick()
};

/**
 * @brief Where a node sits relative to its tree
 */
enum class NodeType : u8 {
	null,          ///< Not set yet
	child,         ///< An ordinary node with a parent inside the same prefab
	root,          ///< The top of a prefab instance, or a parentless node in the cache
	world_root,    ///< The scene root or the top of a global tree, only set by the World
};

/**
 * @brief A warning or error a node shows in the editor's inspector
 *
 * Nodes add these from updateInspectorMessages() to flag bad setups, like a Volume with zero scale. Two messages are
 * the same message when their `id` matches, so adding one again replaces the text instead of stacking it.
 */
struct NodeMessage {
	/// How loud the inspector shows the message
	enum Severity : u8 {
		warning,           ///< The node still works but there might be some problems
		error              ///< The node won't behave as configured or won't be able to work at all
	} severity;          ///< How loud the inspector shows the message

	u8 id;               ///< Identity of the message within one node type, pick a custom unique number per message
	std::string text;    ///< What the inspector prints

	                     // operators

	/**
	 * @brief Compares by id only, so the text can change without creating a duplicate
	 * @param rhs The other message
	 * @return True when both have the same id
	 */
	auto operator==(const NodeMessage& rhs) const noexcept -> bool { return id == rhs.id; }
};

/**
 * @brief Base class of every object in a world: a named, reflected, scriptable entry in a tree
 *
 * A node is a heap object owned by an INodeOwner (the World at runtime, a Workspace in the editor). You refer to it
 * through a Box<Node>, a counted handle that stays safe to test after the node is destroyed. Behavior comes from
 * three places, and they stack: the C++ functions of the node's own type and every reflected base type, then the Lua
 * scripts attached to it, then whatever its children do.
 *
 * @par Lifecycle
 * The engine calls these by name. Declare any of them as a plain member function (they don't need to be `virtual`,
 * and they can be private); the reflection generator finds them and records them in the type's NodeInfo:
 *
 * | Function          | When it runs                                                    | Thread                |
 * |-------------------|-----------------------------------------------------------------|-----------------------|
 * | `load()`          | After the node is read from a prefab, before the tree is linked | loader thread or pool |
 * | `init()`          | Once the whole prefab tree is built, parents before children    | loader thread         |
 * | `begin()`         | When the tree enters the scene or the global list               | main thread           |
 * | `onEnable()`      | After `begin()`, and every time the node becomes enabled again  | caller of enabled()   |
 * | `earlyTick()`     | Every frame, before transforms are synced                       | wave worker           |
 * | `tick()`          | Every frame                                                     | wave worker           |
 * | `fixedTick()`     | Every fixed step (main thread if `time.fixed.parallel` is off)  | wave worker           |
 * | `lateFixedTick()` | Once per frame after the fixed steps, not once per step         | wave worker           |
 * | `lateTick()`      | Every frame, last                                               | wave worker           |
 * | `onDisable()`     | When the node or an ancestor gets disabled                      | caller of enabled()   |
 * | `end()`           | When the tree leaves the scene (moved to cache or swapped out)  | main thread           |
 * | `destroy()`       | From World::destroyNode(), a frame before the memory is freed   | main thread           |
 *
 * Every level of the inheritance chain runs its own copy, base first. If `Node3D` and your `Player : Node3D` both
 * declare `init()`, both run, `Node3D::init()` first. You don't call the base version yourself, and you can't skip it.
 * Tick-phase functions (`earlyTick` to `lateTick`, plus `editorTick`) only run while enabled() is true; the
 * lifecycle ones always run.
 *
 * @par Tree and identity
 * A node's UID is stable and serialized; it's unique within one prefab, not across the world, so two instances of
 * the same prefab hold the same child UIDs. Names are for people and for find(); siblings created at runtime get
 * unique names ("Node", "Node 2", ...), but nothing stops two loaded siblings from sharing one.
 *
 * @par Threads
 * Ticks run on the wave executor's worker threads. A node can read and write its own state freely during its tick.
 * Reading other nodes is only safe if the scheduler knows about it: see addDependsOn() and interactsWith(). Any
 * function here that walks the tree takes the owner's TreeReadLock, so don't call them while you hold a tree lock.
 *
 * @code
 * // spinner.hpp, inside an extension
 * #include <toast/world/node_3d.hpp>
 *
 * class [[ToastNode, Icon("Trackball")]] GAME_API Spinner : public toast::Node3D {
 * public:
 *     [[Reflect, Unit("°/s"), Range(-720, 720)]]
 *     f32 speed = 90.0F;
 *
 *     void tick();    // found by name, no virtual needed
 * };
 *
 * // spinner.cpp
 * #include <toast/time.hpp>
 *
 * void Spinner::tick() {
 *     const f32 angle = glm::radians(speed * static_cast<f32>(toast::Time::delta()));
 *     rotation = glm::angleAxis(angle, glm::vec3(0.0F, 0.0F, 1.0F)) * rotation;
 * }
 * @endcode
 *
 * @see @ref manual_nodes, @ref manual_node_choice, @ref manual_ticking, @ref manual_reflection
 */
class [[ToastNode, Icon("Circle")]] TOAST_API Node {
	friend class INodeOwner;
	friend class World;
	friend class Workspace;
	friend class PlayWorkspace;
	friend class TickScheduler;
	friend class Node3D;
	friend class assets::Prefab;
	friend struct _detail::ControlBox;
	friend struct _detail::NodeCluster;

public:
	/**
	 * @brief Builds a detached node with no owner, no UID and no reflection data
	 *
	 * Don't `new` nodes yourself. INodeOwner::nodeAllocation() calls the type's generated constructor, registers the
	 * control block and wires up the owner and NodeInfo; a node made any other way has no Box and can't join a tree.
	 */
	Node();

	/// Virtual so World can free a derived node through a `Node*`, runs a frame after `destroy()`
	virtual ~Node();

	/**
	 * @brief Returns the serialized id of this node
	 *
	 * Stable across saves and unique within its prefab, not across the world: two instances of one prefab have
	 * children with the same UIDs. Runtime-created nodes get a freshly generated one.
	 *
	 * @return The UID, the reference lives as long as the node
	 */
	[[nodiscard]]
	auto uid() const noexcept -> const UID&;

	/**
	 * @brief Returns the runtime id: the address of this node's control block
	 *
	 * Unique among live nodes in the process and stable for the node's lifetime, but different every run. Good for
	 * hash keys and debug output, useless in a save file.
	 *
	 * @return The control block address as an integer
	 */
	[[nodiscard]]
	auto rid() const noexcept -> std::uintptr_t;

	/**
	 * @brief Returns the display name; not unique and not an identifier
	 * @return A view into the node's own string, it's invalidated by the next name(std::string_view) call
	 */
	[[nodiscard]]
	auto name() const noexcept -> std::string_view;

	/**
	 * @brief Renames the node
	 *
	 * Doesn't check for clashes with siblings and doesn't take the tree lock, so don't rename a node another thread
	 * might be searching by name.
	 *
	 * @param name New display name
	 */
	void name(std::string_view name) noexcept;

	/**
	 * @brief Returns true when the node and every ancestor are enabled
	 *
	 * That's the node's own flag ANDed with the flag it inherits from its parent. Tick functions only run while this
	 * is true.
	 *
	 * @return Whether the node is effectively enabled
	 */
	[[nodiscard]]
	auto enabled() const noexcept -> bool;

	/**
	 * @brief Asks the owner whether this node takes part in rendering, runtime input or gameplay ticks
	 *
	 * Renderers and input extensions use this to skip nodes that live in an editor workspace that isn't playing.
	 *
	 * @param use What the caller is about to do with the node
	 * @return False when the node has no owner or the owner opts out
	 */
	[[nodiscard]]
	auto participatesIn(NodeOwnerParticipation use) const noexcept -> bool {
		return m_owner != nullptr && m_owner->participatesIn(use);
	}

	/**
	 * @brief Returns whether this node's tree is being edited, played or simulated
	 *
	 * The editor runs `load`, `init` and `begin` on a level while you're only
	 * editing it, so code that should only happen in a running game (start
	 * music, lock the mouse, spawn enemies) checks this first. Lua has the same
	 * call as `self:playMode()`.
	 *
	 * @code
	 * void Spawner::begin() {
	 *     if (playMode() == PlayMode::editor) {
	 *         return;
	 *     }
	 *     spawnWave();
	 * }
	 * @endcode
	 *
	 * @return The owner's PlayMode; PlayMode::play for a node with no owner
	 * @threadsafe
	 */
	[[nodiscard]]
	auto playMode() const noexcept -> PlayMode {
		return m_owner != nullptr ? m_owner->playMode() : PlayMode::play;
	}

	/**
	 * @brief Returns the owner that allocated this node: the World, or an editor workspace
	 * @return The owner, or null once the owner has been destroyed and orphaned the node
	 */
	[[nodiscard]]
	auto owner() const noexcept -> INodeOwner* {
		return m_owner;
	}

	/**
	 * @brief Turns the node on or off and tells its children
	 *
	 * Fires `onEnable()`/`onDisable()` on this node and then on every descendant whose own flag is set, along with
	 * the on_enable / on_disable signals. The callbacks run on the calling thread, right now.
	 *
	 * @warning While an ancestor is disabled this call does nothing at all, not even store the flag. A node you
	 * disable inside a disabled parent comes back enabled when the parent does.
	 *
	 * @param value The node's own enabled flag
	 */
	void enabled(bool value) noexcept;

	/**
	 * @brief Returns a Box pointing at this node
	 *
	 * Cheap: it copies the node's own Box and bumps a counter. Use it whenever you need to keep a reference past the
	 * current call.
	 *
	 * @return A Box that goes empty when the node is destroyed
	 */
	[[nodiscard]]
	auto box() const noexcept -> Box<Node>;

	/**
	 * @brief Returns the reflected type of this node
	 *
	 * The NodeInfo knows the type name, the base type, the reflected fields and methods, and which lifecycle
	 * functions exist. It's replaced when the module that defines the type is hot-reloaded.
	 *
	 * @return The type info, owned by the NodeRegistry; null only for nodes built outside an owner
	 */
	[[nodiscard]]
	auto info() const -> const NodeInfo*;

	/**
	 * @brief Returns the prefab this node is an instance of
	 * @return The handle, which is empty (UID 0) when the node isn't the root of a prefab instance
	 */
	[[nodiscard]]
	auto sourcePrefab() const noexcept -> const assets::Handle<assets::Prefab>&;

	/**
	 * @brief Returns true when this node is the root of an instanced prefab
	 *
	 * Instance roots are the boundaries that UID lookups stop at: find(const UID&) doesn't descend into another
	 * instance's interior.
	 *
	 * @return Whether sourcePrefab() names a prefab
	 */
	[[nodiscard]]
	auto isInstanceRoot() const noexcept -> bool;

	/**
	 * @brief Returns the root of the prefab instance this node belongs to
	 *
	 * Walks up until it hits an instance root or a node with no parent. This is not World::root(); for the scene
	 * root use `find("world")`.
	 *
	 * @return The nearest instance root, which may be this node
	 */
	[[nodiscard]]
	auto root() const noexcept -> Box<Node>;

	/**
	 * @brief Returns which world tree the node is in
	 * @return The state, shared by the whole subtree
	 */
	[[nodiscard]]
	auto state() const noexcept -> NodeState {
		return m_state;
	}

	/**
	 * @brief Returns the node's role in its tree
	 * @return Child, prefab root or world root
	 */
	[[nodiscard]]
	auto type() const noexcept -> NodeType {
		return m_type;
	}

	/**
	 * @brief Returns the node's event listener, creating it on first use
	 *
	 * Nodes that never call this pay 8 bytes for an empty pointer. The listener is muted when the owner doesn't
	 * receive events (an editor workspace that isn't playing) and dropped when the node is destroyed, so
	 * subscriptions made through it never outlive the node.
	 *
	 * @return The listener, owned by the node
	 * @see @ref manual_events
	 */
	[[nodiscard]]
	auto listener() noexcept -> event::Listener&;

	/**
	 * @brief Returns the parent and makes this node tick after it
	 *
	 * The call registers a dependency from the parent to this node with the owner, because reading your parent during
	 * a tick is only safe if the parent has already finished. It takes the tree read lock.
	 *
	 * @note The dependency only changes the schedule the next time the owner recomputes its graph (on a hierarchy
	 * change). Call it in `init()` if you rely on the ordering.
	 *
	 * @return The parent, or an empty Box for a root
	 */
	[[nodiscard]]
	auto parent() noexcept -> Box<Node>;

	/**
	 * @brief Returns the children without locking
	 *
	 * Only safe when nothing can add or remove children at the same time: on the main thread outside the tick
	 * phases, or from a node's own tick for its own children if no one else spawns under it. Use childrenSnapshot()
	 * otherwise.
	 *
	 * @return The live list, in creation order
	 */
	[[nodiscard]]
	auto children() const noexcept -> const std::vector<Box<Node>>& {
		return m_children;
	}

	/**
	 * @brief Copies the children under the tree read lock
	 * @return A copy you can iterate while other threads create or destroy nodes
	 * @threadsafe
	 */
	[[nodiscard]]
	auto childrenSnapshot() const -> std::vector<Box<Node>>;

	/**
	 * @brief Creates a new child of the given reflected type and brings it fully to life right away
	 *
	 * The child gets a fresh UID, a unique name based on the type ("Spinner", "Spinner 2", ...), and runs `init()`,
	 * `begin()` and `onEnable()` before this returns. An unknown type name falls back to `toast::Node`.
	 *
	 * Safe to call from a tick on a worker thread: linking into the tree takes the tree write lock. The new node
	 * won't tick until the owner rebuilds its schedule.
	 *
	 * @warning Only works on nodes in the `root` or `global` state. On cached or loading nodes it hits
	 * `TOAST_NOT_IMPLEMENTED` and returns an empty Box.
	 *
	 * @param type Full reflected type name, for example `"toast::Node3D"`
	 * @return The new child
	 *
	 * @code
	 * Box<Node> marker = create("toast::Node3D");
	 * marker.as<toast::Node3D>()->position = glm::vec3(0.0F, 0.0F, 2.0F);
	 * @endcode
	 */
	auto create(std::string_view type = "toast::Node") noexcept -> Box<Node> {
		if (m_state == NodeState::root or m_state == NodeState::global) {
			return m_owner->requestRuntimeCreate(*this, type);
		}

		// TODO: implement
		TOAST_NOT_IMPLEMENTED;
		return {};
	}

	/**
	 * @brief Instantiates a prefab as a child of this node, synchronously
	 *
	 * Loads the prefab, builds the whole instance on the calling thread, gives its root a fresh UID and runs `init()`,
	 * `begin()` and `onEnable()` over it before returning. Big prefabs stall the caller; World::loadNode() is the
	 * asynchronous path for whole scenes.
	 *
	 * @warning Same state rule as create(): only `root` and `global` nodes can spawn
	 *
	 * @param uid The prefab asset
	 * @return The instance root, or an empty Box if the prefab couldn't be loaded
	 */
	auto spawn(UID uid) noexcept -> Box<Node> {
		if (m_state == NodeState::root or m_state == NodeState::global) {
			return m_owner->requestRuntimeSpawn(*this, uid);
		}

		// TODO: implement
		TOAST_NOT_IMPLEMENTED;
		return {};
	}

	/**
	 * @brief Instantiates a prefab by asset URI as a child of this node
	 *
	 * Resolves the URI and forwards to spawn(UID). Logs a warning and returns an empty Box when the URI doesn't name
	 * an asset.
	 *
	 * @param uri Asset URI of the prefab, in the `assets://` scheme or any mounted pack scheme
	 * @return The instance root, or an empty Box
	 */
	auto spawn(std::string_view uri) noexcept -> Box<Node> {
		if (m_state == NodeState::root or m_state == NodeState::global) {
			return m_owner->requestRuntimeSpawn(*this, uri);
		}

		// TODO: implement
		TOAST_NOT_IMPLEMENTED;
		return {};
	}

	/**
	 * @brief Finds the first node matching a name path, depth-first
	 *
	 * The query is a `/`-separated list of names, optionally prefixed with `node://`. Each segment is searched for
	 * anywhere below the previous match (not only among direct children), and the first hit wins. The first segment
	 * may pick a starting point:
	 *
	 * | Query                 | Starts from                                              |
	 * |-----------------------|----------------------------------------------------------|
	 * | `"Arm/Hand"`          | this node                                                |
	 * | `"root/Arm"`          | the top of this node's tree (follows parents to the end) |
	 * | `"world/Player"`      | World::root()                                            |
	 * | `"global/Music"`      | each global tree in turn                                 |
	 * | `"world"`, `"root"`   | returns that node itself                                 |
	 *
	 * A plain name matches this node too if it has that name. Any URI scheme other than `node://` is an error.
	 * `find("global")` with no path is rejected as ambiguous; use search() for that.
	 *
	 * Takes the tree read lock, so it's safe from a tick, but it walks the subtree every call. Look things up in
	 * `init()` or `begin()` and keep the Box.
	 *
	 * @param query The path to look for
	 * @return The first match, or an empty Box
	 *
	 * @code
	 * Box<Node> camera = find("world/Camera");
	 * Box<Node> muzzle = find("Gun/Muzzle");
	 * @endcode
	 */
	[[nodiscard]]
	auto find(std::string_view query) -> Box<Node>;

	/**
	 * @brief Finds a node by UID inside this node's prefab instance
	 *
	 * Searches from root(), depth-first, and doesn't descend into nested prefab instances (their interiors have their
	 * own UID namespace). This is how serialized node references resolve.
	 *
	 * @param uid The UID to look for
	 * @return The node, or an empty Box
	 */
	[[nodiscard]]
	auto find(const UID& uid) -> Box<Node>;

	/**
	 * @brief Returns every node matching a name path
	 *
	 * Same syntax as find(std::string_view). The segments before the last one are resolved like find() (first match,
	 * stopping at prefab instance boundaries); the last segment collects every node with that name below, crossing
	 * into nested instances. `search("global")` lists the global trees.
	 *
	 * @note `root/` means something slightly different here: search() starts at the nearest prefab instance root
	 * (root()), while find() starts at the very top of the tree.
	 *
	 * @param query The path to look for
	 * @return All matches in depth-first order; empty when nothing matched
	 */
	[[nodiscard]]
	auto search(std::string_view query) -> std::vector<Box<Node>>;

	/**
	 * @brief Returns the direct children that are, or derive from, a reflected type
	 * @param type The type to match, for example `toast::nodeTypeInfo<toast::Node3D>()`, null returns nothing
	 * @return Matching children in order
	 * @threadsafe
	 */
	[[nodiscard]]
	auto childrenOfType(const NodeInfo* type) const -> std::vector<Box<Node>>;

	/**
	 * @brief Returns every descendant that is, or derives from, a reflected type
	 *
	 * Depth-first, excluding this node, and it does cross into nested prefab instances
	 *
	 * @param type The type to match, null returns nothing
	 * @return Matching descendants in depth-first order
	 * @threadsafe
	 */
	[[nodiscard]]
	auto searchType(const NodeInfo* type) const -> std::vector<Box<Node>>;

	/**
	 * @brief Makes this node tick after `other` in every phase
	 *
	 * Use it when your tick reads state that `other` writes in its own tick: a camera that follows a player, a
	 * weapon that reads its holder's aim. The scheduler then never puts the two in the same wave. A cycle of
	 * dependencies is allowed; the nodes in it get grouped into one cluster that ticks serially.
	 *
	 * @note The edge is stored immediately but only reaches the schedule when the owner recomputes it, which happens
	 * on hierarchy changes (root swap, attach, cache, destroy). Call this in `init()`, which runs before the tree
	 * enters the scene.
	 *
	 * @param other The node that must finish first
	 * @see @ref manual_ticking
	 */
	void addDependsOn(Node& other);

	/**
	 * @brief Removes an edge added with addDependsOn()
	 *
	 * Same timing caveat: the schedule changes on the next recompute
	 *
	 * @param other The node this one no longer waits for
	 */
	void removeDependsOn(Node& other);

	/**
	 * @brief Tells the scheduler that this node calls into `other`'s Lua during its ticks
	 *
	 * Lua interpreters aren't thread-safe. Two nodes in the same wave may run on two threads, so when one of them
	 * calls a function a script gave it, or touches the other's script variables, both must run on the interpreter
	 * that owns those scripts. An interaction makes the wave planner put the two nodes' interpreters in one job.
	 * Unlike addDependsOn() it doesn't order them, and it takes effect on the next frame.
	 *
	 * @param other The node whose scripts this one touches
	 */
	void interactsWith(Node& other);

	/**
	 * @brief Returns the runtime that holds this node's Lua script instances
	 * @return The runtime, owned by the node, or null when the node has no scripts
	 */
	[[nodiscard]]
	auto scriptRuntime() noexcept -> scripting::ScriptRuntime* {
		return m_script_runtime.get();
	}

	/**
	 * @brief Returns true if the node's type chain or its scripts define any of the given functions
	 *
	 * The scheduler calls this to leave out nodes that have nothing to run in a phase
	 *
	 * @param mask One or more TickFunctionList flags
	 * @return Whether any flag in `mask` has an implementation
	 */
	[[nodiscard]]
	auto hasTickFunction(TickFunctionList mask) const noexcept -> bool;

	/**
	 * @brief Returns the interpreter this node runs Lua on while it executes `func`, or nothing when it runs none
	 *
	 * That's the interpreter of its own scripts when they define `func`. For a C++ node that calls functions a script
	 * handed it, it's the interpreter those functions live on, as reported by luaAffinity().
	 *
	 * The wave planner keeps every item that shares an interpreter in one job, so two threads never enter the same
	 * interpreter at once.
	 *
	 * @param func The phase about to run
	 * @return Index of the interpreter in the LuaState pool
	 */
	[[nodiscard]]
	auto scriptVm(TickFunctionList func) const noexcept -> std::optional<usize>;

	/**
	 * @brief Returns the interpreter of this node's scripts regardless of phase
	 *
	 * Used for interaction partners: if another node touches this one's scripts, it needs this interpreter even in a
	 * phase this node doesn't run
	 *
	 * @return The interpreter index, luaAffinity() when there are no script instances, or nothing
	 */
	[[nodiscard]]
	auto scriptVmAny() const noexcept -> std::optional<usize>;

	/**
	 * @brief Returns true if call() with this name would reach something
	 * @param name A reflected C++ method or a function defined by one of the node's scripts
	 * @return Whether either exists
	 */
	[[nodiscard]]
	auto hasCallable(std::string_view name) const noexcept -> bool;

	/**
	 * @brief Rebuilds the script runtime and replays the lifecycle the node had already reached
	 *
	 * The old instances get `onDisable`, `_end` and `destroy` as appropriate, the scripts are reloaded, exported
	 * variables whose path, kind and arrayness still match are copied over, editor-made Lua signal connections are
	 * restored, and the new instances get `load`, `init`, `begin` and `onEnable` up to where the node was. The
	 * editor calls this on hot reload. It logs how many values survived.
	 *
	 * @mainthread
	 */
	void reloadScripts() noexcept;

	/**
	 * @brief Returns the Lua scripts attached to this node, in run order
	 * @return The script handles, the list is reflected, so prefabs save it
	 */
	[[nodiscard]]
	auto scripts() const noexcept -> const std::vector<assets::Handle<assets::Script>>& {
		return m_scripts;
	}

	/**
	 * @brief Replaces the attached scripts and rebuilds the runtime
	 *
	 * Unlike reloadScripts() this doesn't replay any lifecycle: the new instances start cold and won't see `init` or
	 * `begin` until the node goes through them again. Exported variables reset to their script defaults.
	 *
	 * @param scripts The new list, in run order
	 */
	void setScripts(std::vector<assets::Handle<assets::Script>> scripts) noexcept {
		m_scripts = std::move(scripts);
		loadScripts();
		onScriptsReloaded();
	}

	/**
	 * @brief Appends one script and rebuilds the runtime
	 *
	 * Same caveat as setScripts(): the whole runtime is rebuilt, so the existing scripts lose their state too, and
	 * nothing replays `init` or `begin`. Attach scripts in the prefab when you can
	 *
	 * @param script The script to add
	 */
	void addScript(const assets::Handle<assets::Script>& script) noexcept {
		m_scripts.push_back(script);
		loadScripts();
	}

	/**
	 * @brief Calls a method by name on the C++ type chain and on every attached script
	 *
	 * The reflected C++ method runs first if the type has one (the most derived one wins for the return value), then
	 * every script instance that defines a function with that name. Arguments are copied into `std::any` for the
	 * scripts. Script return values are dropped.
	 *
	 * This goes through reflection and Lua, so it's for gameplay glue (signals, interaction), not hot loops.
	 *
	 * @tparam R    Return type of the C++ method, defaults to `void`
	 * @tparam Args Argument types; must match the reflected method's parameters
	 * @param name  Method name
	 * @param args  Arguments
	 * @return The C++ method's result, or a value-initialized `R` when only scripts handled it
	 */
	template<typename R = void, typename... Args>
	auto call(std::string_view name, Args&&... args) -> R {
		std::array<std::any, sizeof...(Args)> any_args {std::any(std::decay_t<Args>(args))...};
		if constexpr (std::is_void_v<R>) {
			if (m_info && m_info->getMethod(name)) {
				_detail::callMethodChain(m_info, this, name, args...);
			}
			_detail::callNodeScripts(this, name, any_args);
		} else {
			R result {};
			if (m_info && m_info->getMethod(name)) {
				result = _detail::callMethodChain<R>(m_info, this, name, args...);
			}
			_detail::callNodeScripts(this, name, any_args);
			return result;
		}
	}

	/**
	 * @brief Reads a reflected field, or a script variable when no field has that name
	 *
	 * The type has to match exactly; a mismatch or a missing name returns `T{}`, with no error
	 *
	 * @tparam T   The field's C++ type
	 * @param name Field name as reflected (`speed`, `m_priority`), or an exported script variable
	 * @return The value, or `T{}`
	 */
	template<typename T>
	[[nodiscard]]
	auto get(std::string_view name) const -> T {
		if (m_info) {
			if (const auto* f = m_info->getField(name)) {
				std::any v = f->get(const_cast<Node*>(this));
				if (auto* p = std::any_cast<T>(&v)) {
					return *p;
				}
			}
		}
		std::any v = _detail::getNodeScriptVar(this, name);
		if (auto* p = std::any_cast<T>(&v)) {
			return *p;
		}
		return T {};
	}

	/**
	 * @brief Writes a reflected field and a script variable with the same name, if they exist
	 *
	 * A field write is followed by onReflectedFieldChanged(). Both writes are attempted, so a field and a script
	 * variable that share a name both change
	 *
	 * @tparam T    The value type; must match the field's type
	 * @param name  Field or script variable name
	 * @param value New value
	 */
	template<typename T>
	void set(std::string_view name, const T& value) {
		if (m_info) {
			if (const auto* f = m_info->getField(name)) {
				f->set(this, std::any(value));
				onReflectedFieldChanged(f->name);
			}
		}
		_detail::setNodeScriptVar(this, name, std::any(value));
	}

	/**
	 * @brief Fires when the node becomes enabled, after the `onEnable()` of every level of its type has run
	 *
	 * Carries this node's Box. Listeners run on the thread that changed the flag. Fires once, however deep the
	 * type's inheritance chain is, and before the node's Lua scripts get their `onEnable`.
	 *
	 * @see @ref manual_signals
	 */
	signals::Signal<Box<Node>> on_enable;

	/// Fires once when the node becomes disabled, after its `onDisable()` functions
	signals::Signal<Box<Node>> on_disable;

	/// Fires after the node's `begin()` functions, when its tree enters the scene
	signals::Signal<Box<Node>> on_begin;

	/// Fires after the node's `end()` functions, when its tree leaves the scene
	signals::Signal<Box<Node>> on_end;

protected:
	/// The owner that allocated the node, set once by INodeOwner::nodeAllocation(), cleared if the owner dies first
	INodeOwner* m_owner = nullptr;

	/**
	 * @brief Called after a reflected field changes through set(), the inspector or an asset rebind
	 *
	 * Override it to rebuild derived data, like a mesh after its size field changed. Not called for plain C++
	 * assignments. The argument is the field's reflected name.
	 */
	virtual void onReflectedFieldChanged(std::string_view /*field_name*/) { }

	/// Called after the script runtime was rebuilt by reloadScripts() or setScripts()
	virtual void onScriptsReloaded() { }

	/// Called before the script runtime is torn down for a rebuild; drop anything that points into the old scripts
	virtual void onScriptsReloading() { }

	/**
	 * @brief Names the Lua interpreter a C++ node needs while it ticks, if any
	 *
	 * Override it when your C++ tick calls Lua functions that scripts handed you (a callback, a state machine
	 * table). The scheduler then runs your tick on the job that owns that interpreter.
	 *
	 * @return The interpreter index, or nothing when the node never enters Lua from C++
	 */
	[[nodiscard]]
	virtual auto luaAffinity() const noexcept -> std::optional<usize> {
		return std::nullopt;
	}

	/**
	 * @brief Called when the editor changes an exported script variable
	 *
	 * The argument is `"<instance>:<variable path>"`, for example `"0:speed"`.
	 */
	virtual void onScriptVarChanged(std::string_view /*path*/) { }

	/// Called by the editor before it draws the inspector; add or remove NodeMessage entries here
	virtual void updateInspectorMessages() { }

	/**
	 * @brief Returns the choices the inspector offers as a dropdown for the field named by the argument
	 * @return The options, or an empty list for a plain text box
	 */
	[[nodiscard]]
	virtual auto inspectorOptions(std::string_view /*field_name*/) -> std::vector<std::string> {
		return {};
	}

	/**
	 * @brief Shows a message in the inspector, replacing any message with the same id
	 * @param message The message to add or update
	 */
	void addInspectorMessage(const NodeMessage& message) {
		for (auto& existing : m_messages) {
			if (existing == message) {
				existing = message;
				return;
			}
		}
		m_messages.emplace_back(message);
	}

	/**
	 * @brief Removes a message added with addInspectorMessage(), matched by id
	 * @param message A message with the id to remove; the text is ignored
	 */
	void removeInspectorMessage(const NodeMessage& message) { m_messages.remove(message); }

private:
	/// Set when this node is a prefab reference that would contain itself, so it was left unresolved
	bool m_recursive_prefab = false;

public:
	/**
	 * @brief Returns true when the prefab this node instances would contain itself
	 *
	 * The instance is left empty and the inspector shows "Cannot have prefab inside itself"
	 *
	 * @return Whether instantiation stopped here because of a cycle
	 */
	[[nodiscard]]
	auto isRecursivePrefab() const noexcept -> bool {
		return m_recursive_prefab;
	}

private:
	[[Reflect, Hidden]]
	UID m_uid;             ///< Serialized id, unique within one prefab
	std::string m_name;    ///< Display name

	// vars

	/// The node's own enabled flag, the one the inspector checkbox and enabled(bool) set
	[[Reflect, Hidden]]
	bool m_local_enabled = false;
	/// True when every ancestor is enabled, enabled() is this AND m_local_enabled
	bool m_inherited_enabled = false;

	/// Parent link, saved as the parent's UID; prefab loading rebuilds the tree from it
	[[Reflect, Name("Parent"), InspectorNoModify]]
	Box<Node> m_parent;

	/// The prefab this node instances, non-empty only on instance roots
	[[Reflect, Name("Prefab"), InspectorNoModify]]
	assets::Handle<assets::Prefab> m_source_prefab;

	/// Which world tree the node is in
	NodeState m_state = NodeState::null;

	/// The node's role in its tree
	NodeType m_type = NodeType::null;

	/**
	 * @brief The wave index this node got in each phase; 255 means not scheduled
	 *
	 * Indices: 0 early_tick, 1 tick, 2 late_fixed_tick, 3 late_tick, 4 fixed_tick. Written by
	 * TickScheduler::optimizeWaves() and only read by debugging tools.
	 */
	std::array<u8, 5> m_wave = {255, 255, 255, 255, 255};

	/// The node's own handle
	Box<Node> m_box;

	/// Reflected type information, swapped by refreshInfo() after a module reload
	const NodeInfo* m_info = nullptr;

	/// Type name used to look m_info up again after a hot reload
	std::string m_reflect_type_name;

	/// True for nodes inside a nested prefab instance (below its instance root)
	bool m_prefab_interior = false;

	/// Children in creation order
	std::vector<Box<Node>> m_children;

	/// The prefab chunk of a nested instance that couldn't be resolved, kept so saving writes it back unchanged
	std::shared_ptr<const assets::Prefab::BasicNode> m_unresolved_chunk;

	/// The prefab chunk of a node whose type no loaded module provides, kept so saving doesn't lose its data
	std::shared_ptr<const assets::Prefab::BasicNode> m_missing_chunk;

	/// Signal connections from the prefab whose signal this type doesn't have, kept so they survive a save
	std::vector<assets::Prefab::Signal> m_dormant_signals;

public:
	/**
	 * @brief Returns the type name this node was saved with when that type isn't loaded
	 *
	 * Such a node is loaded as a plain `toast::Node` and keeps its original data for saving. The engine also reports
	 * the missing types once per frame through `event::MissingNodeTypes`.
	 *
	 * @return The missing type's name, or an empty view when the real type is loaded
	 */
	[[nodiscard]]
	auto missingType() const noexcept -> std::string_view {
		return m_missing_chunk ? std::string_view(m_missing_chunk->type) : std::string_view {};
	}

private:
	/// Lazily created event listener
	std::unique_ptr<event::Listener> m_listener = nullptr;

	/// Attached Lua scripts, in run order
	[[Reflect]]
	std::vector<assets::Handle<assets::Script>> m_scripts;

	/// One instance per script, all on one interpreter, null when m_scripts is empty
	std::unique_ptr<scripting::ScriptRuntime> m_script_runtime;

	/// Script placement group, nodes from one prefab instance share a group so they tend to land on one interpreter
	u64 m_script_group = 0;
	/// Interpreter the scripts were placed on, kept across rebuilds so a reload lands on the same one
	std::optional<usize> m_script_vm;

	/// Lifecycle stages this node has reached, so reloadScripts() can replay them for fresh script instances
	enum LifecycleBits : u8 {
		lifecycle_loaded = 1 << 0,         ///< `load` ran
		lifecycle_initialized = 1 << 1,    ///< `init` ran
		lifecycle_begun = 1 << 2,          ///< `begin` ran and `end` hasn't
		lifecycle_enabled = 1 << 3,        ///< `onEnable` ran and `onDisable` hasn't
	};

	/// LifecycleBits the node currently has
	u8 m_lifecycle = 0;

	/**
	 * @brief Returns the parent without locking and without registering a dependency
	 * @return The parent Box; callers must hold the tree lock or be on the main thread outside ticks
	 */
	[[nodiscard]]
	auto parentInternal() const noexcept -> Box<Node> {
		return m_parent;
	}

	/**
	 * @brief root() for callers that already hold the tree lock
	 * @return The nearest instance root
	 */
	[[nodiscard]]
	auto rootUnlocked() const noexcept -> Box<Node>;

	/**
	 * @brief Updates the flag inherited from the parent and fires enable callbacks if the effective state changed
	 * @param value Whether the parent is now effectively enabled
	 */
	void inheritedEnabled(bool value) noexcept;

	/**
	 * @brief Sets the state of this node and every descendant
	 * @param state The new state
	 */
	void changeNodeState(NodeState state) noexcept;

	/**
	 * @brief Runs one lifecycle or tick function: the C++ chain, then the scripts
	 *
	 * Scripts only run when `info` is the node's own type, so recursive calls for base types don't run them twice
	 *
	 * @param info      Type level to start from, normally info()
	 * @param func_type Exactly one TickFunctionList flag
	 */
	void callTick(const NodeInfo* info, TickFunctionList func_type) noexcept;

	/**
	 * @brief Runs the C++ functions for one stage, base type first, and fires the matching signal
	 *
	 * Also updates m_lifecycle and warns at `init` if the node has scripts but no runtime. Tick phases are skipped
	 * while the node is disabled
	 *
	 * @param info      The type level to run; recurses into `info->base_type` first
	 * @param func_type Exactly one TickFunctionList flag
	 */
	void callTickNative(const NodeInfo* info, TickFunctionList func_type) noexcept;

	/**
	 * @brief Runs the script side of one stage, tick phases are skipped while disabled
	 * @param func_type Exactly one TickFunctionList flag
	 */
	void callTickScripts(TickFunctionList func_type) noexcept;

	/**
	 * @brief Runs a stage on this node, then on each child recursively, serially
	 *
	 * Children are snapshotted before this node runs, so children it creates during the call aren't visited twice
	 *
	 * @param info      This node's type info
	 * @param func_type The stage
	 */
	void propagateCallTick(const NodeInfo* info, TickFunctionList func_type) noexcept;

	/**
	 * @brief Fires `onEnable` down an already-enabled subtree
	 *
	 * Used when a tree enters the scene: the flags are set already, so enabled(true) would be a no-op. Skips
	 * children whose own flag is off, and their subtrees.
	 */
	void propagateEnable() noexcept;

	/// Looks the type up again by name and swaps m_info if a module reload replaced it
	void refreshInfo();

	/**
	 * @brief Throws away the script runtime and builds a new one from m_scripts
	 *
	 * The old runtime is retired, not freed, because it may be running right now (a script that changes its own
	 * node's scripts). No lifecycle functions are called.
	 */
	void loadScripts() noexcept;

	/// Inspector messages, see addInspectorMessage()
	std::list<NodeMessage> m_messages;
};

}

/**
 * @brief Casts a node to a reflected type, checking with the type's NodeInfo instead of RTTI
 *
 * Works across module boundaries where `dynamic_cast` can fail, because it compares NodeInfo pointers from the
 * registry.
 *
 * @tparam T The target node type, must be reflected
 * @param n  The node, may be null
 * @return `n` as a `T*`, or null when `n` is null or isn't a `T`
 *
 * @code
 * if (auto* body = reflect_cast<toast::Node3D>(&*other)) {
 *     body->position.z += 1.0F;
 * }
 * @endcode
 */
template<typename T>
auto reflect_cast(toast::Node* n) -> T* {    // NOLINT
	if (n && n->info() && n->info()->isA(toast::nodeTypeInfo<T>())) {
		return static_cast<T*>(n);
	}
	return nullptr;
}

#undef NODEFILE
#include <toast/events/signals.inl>

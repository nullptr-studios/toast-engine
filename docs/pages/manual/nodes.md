@page manual_nodes How nodes work

@tableofcontents

Everything you can put in a Toast Engine scene is a node. A light is a node, a collider is a node, the level itself is a
node with a few thousand children. There's no second kind of object hiding behind them: no actors, no components,
no entities. A node has a name, a UID, a parent, a list of children, some reflected fields, maybe a few Lua scripts,
and a type that decides what it does every frame.

This page is about the life of one node and the tree it lives in. When you're wondering whether a feature should be
a child node, a script or a new C++ type, read @ref manual_node_choice. If you came from an ECS engine and want to
know why we didn't build one, read @ref manual_node_models.

## A node's type

The smallest useful node is a C++ class with one attribute on it:

```cpp
// spinner.hpp
#include <toast/world/node_3d.hpp>

class [[ToastNode, Icon("Trackball")]] GAME_API Spinner : public toast::Node3D {
public:
	[[Reflect, Unit("°/s"), Range(-720, 720)]]
	f32 speed = 90.0F;

	void tick();
};

// spinner.cpp
#include <toast/time.hpp>

void Spinner::tick() {
	const f32 angle = glm::radians(speed * static_cast<f32>(Time::delta()));
	rotation = glm::angleAxis(angle, glm::vec3(0.0F, 0.0F, 1.0F)) * rotation;
}
```

`[[ToastNode]]` tells the reflection generator to describe the class. `[[Reflect]]` on `speed` puts it in the
inspector and in saved prefabs. `tick()` isn't virtual and isn't marked; the generator finds it by name and records
it in the type's `NodeInfo`. That's the whole contract. @ref manual_reflection covers the attributes, and the
@ref tutorial_node_type tutorial builds one of these in a real extension.

`toast::Node` is the base of everything. `toast::Node3D` adds a position, rotation and scale relative to the nearest
Node3D ancestor. Toast Engine is Z-up and Y-forward, so `+Z` is up, `+Y` is forward and `+X` is right.

## Lifetime

A node goes through the same stages every time, whether it came out of a level file, a `spawn()` call or the
editor's Add Node menu.

\htmlonly<pre class="mermaid">
stateDiagram-v2
  direction LR
  [*] --> Built: allocate, read fields
  Built --> Loaded: load()
  Loaded --> Initialized: init()
  Initialized --> Live: begin(), onEnable()
  Live --> Live: earlyTick / tick / fixedTick / lateTick
  Live --> Parked: onDisable(), end()
  Parked --> Live: begin(), onEnable()
  Parked --> Dying: destroy()
  Dying --> [*]: freed next frame
</pre>\endhtmlonly

These are the functions the engine calls, by name, if your type declares them. They can be private.

| Function | When it runs | Thread |
|---|---|---|
| `load()` | Right after the node's fields are read from the prefab, before the tree is linked | loader thread or a pool worker |
| `init()` | Once the whole tree is built, parents before children | the loader thread, or whoever called `create()`/`spawn()` |
| `begin()` | When the tree goes live: becomes the scene, goes global, gets attached, or was just created | main thread, or the creating thread |
| `onEnable()` | After `begin()`, and every time the node becomes enabled again | the thread that changed the flag |
| `earlyTick()` | Every frame, before transforms are synced | wave workers |
| `tick()` | Every frame | wave workers |
| `fixedTick()` | Every fixed step | wave workers |
| `lateFixedTick()` | Once per frame, after all the fixed steps | wave workers |
| `lateTick()` | Every frame, last | wave workers |
| `onDisable()` | When the node or an ancestor gets disabled, and before `end()` | the thread that changed the flag |
| `end()` | When the tree stops being live (moved to the cache, swapped out) | main thread |
| `destroy()` | When the tree is destroyed, a frame before the memory goes | main thread |
| `editorTick()` | In the editor, on the active workspace, while nothing is playing | editor tick thread |

Two things in that table catch people. `lateFixedTick()` sounds like it runs after every fixed step, and it
doesn't: it runs once a frame, after the last one. And "main thread" means the thread that calls `toast_tick`. In
the editor that's a background thread, not the UI thread.

Every reflected level of the inheritance chain runs its own copy, base first. If `Node3D` declares `init()` and so
does your `Spinner`, both run, `Node3D::init()` first. You don't call the base version yourself and you can't skip
it. That's deliberate: `Node3D::init()` is where the node finds its transform parent, and a derived class that
forgot to forward the call would silently break its transform.

The tick functions only run while the node is enabled. The lifecycle ones (`init`, `begin`, `end` and the rest)
always run. Lua scripts on the node get the same calls, after the C++ chain, under the same names except `end`,
which is a Lua keyword and becomes `_end`. See @ref scripting_lifecycle.

A node that declares no per-frame function at all costs nothing per frame. The scheduler leaves it out of every
wave. A big static level with a hundred ticking nodes in it ticks a hundred nodes.

\hood
The functions are found by `tools/reflection_generator/Rules/TickFunctions.cs` and stored as plain function
pointers in `NodeInfo::functions`, one per hook, only for the hooks that exact class declares. At run time
`Node::callTickNative()` recurses down `NodeInfo::base_type` and calls each level's pointer, so there's no vtable
involved. They're called with no arguments, which is why `void tick(f64 dt)` won't compile: read
`Time::delta()` instead. The `on_enable`, `on_disable`, `on_begin` and `on_end` signals fire once, after the
most derived level has run.

`save()` runs right before a node's fields are written out by `Prefab::serializeNode`, so it can copy runtime state
into saved fields. That happens more often than "when the user saves": the editor also serializes the tree for undo
steps, autosave and the snapshot Play makes, so keep `save()` cheap and free of side effects. @ref manual_prefabs has
the details.
\endhood

## The tree

Nodes are owned by a node owner, not by their parent. At runtime there's one owner, the World. The editor adds its
own (an edit workspace per open prefab, and a play workspace while you're playing), each with its own tree, its own
schedule and its own lock. Every node keeps a pointer back to its owner, and anything that walks the tree or changes
it goes through that owner.

@dot
digraph {
  rankdir=TB; node [shape=box, fontname=Helvetica, fontsize=10];
  Engine -> "owners:: registry";
  "owners:: registry" -> World;
  "owners:: registry" -> "Edit workspace";
  "owners:: registry" -> "Play workspace";
  World -> "root tree (the scene)";
  World -> "global trees";
  World -> "cached trees";
  "root tree (the scene)" -> Player -> Camera;
  "root tree (the scene)" -> "Level geometry";
}
@enddot

The World keeps three kinds of tree. The root is the current scene. Global trees live beside it and survive a scene
change, which is where music, a HUD or a save-game manager go. Cached trees are loaded and initialized but parked:
they don't tick, and swapping one in is instant. @ref manual_world covers how trees move between those places.

A node's `state()` tells you which one it's in, and the whole subtree shares it. Only nodes in the `root` or
`global` state tick, and only they can create children at runtime.

### Owners

You rarely touch an owner directly. What matters is what follows from the design. Two nodes from different owners
are in different universes: an edit workspace's copy of your player and the play workspace's copy share no state
and no schedule. Each owner has its own tree lock, so the editor can walk one tree while the game mutates another.
And when the module that registered an owner unloads, the owner goes with it (at unload step 1), before the
module's node types are unregistered at step 500. Nodes never outlive the code that defines them.

## Holding on to nodes

Never keep a `Node*` across frames. Keep a `toast::Box<Node>`, or a `Box<YourType>`.

A Box is one pointer to the node's control block, which holds a reference count and the node pointer. When the node
is destroyed the owner clears that pointer, and every Box to it starts answering `exists() == false` instead of
dangling. A Box never keeps a node alive; the world decides when a node dies, and the Box only lets you notice.
Copying one costs a relaxed atomic increment and dereferencing costs nothing.

```cpp
class [[ToastNode]] GAME_API Turret : public toast::Node3D {
public:
	[[Reflect]]
	toast::Box<toast::Node3D> target;    // picked in the inspector, saved as a UID

	void tick() {
		if (target.exists()) {
			lookAt(target->world_position);
		}
	}
};
```

`box.as<T>()` narrows to a derived type and returns an empty Box if the node isn't one. It checks through
`NodeInfo`, so it works across extension boundaries where `dynamic_cast` can fail. `reflect_cast<T>(node_ptr)`
does the same for raw pointers.

Nodes are only freed at the start of `World::tick()`, on the main thread, outside any tick phase. So a Box that
exists when your tick starts stays valid until your tick ends, even if someone destroys the node meanwhile.

## UIDs and names

Every node has two identities and they're for different people.

The UID (`uid()`) is a 64-bit id, written as 11 characters of base64url in files. It's stable across saves, and it's
how prefabs store parent links and node references. It's unique within one prefab, not across the world. Two
instances of the same enemy prefab have children with identical UIDs, which is what lets an instance stay linked to
its source file. Nodes made at runtime get a fresh one.

The name (`name()`) is for humans and for path queries. Nothing enforces uniqueness among loaded siblings. Nodes made
at runtime get a unique name among their siblings ("Spinner", "Spinner 2", "Spinner 3"), and a name that already ends
in a number continues from it, so a copy of "Crate 4" becomes "Crate 5".

There's a third, `rid()`, the control block's address. It's unique among live nodes in the process and different
every run, which makes it a good hash key and useless in a save file.

## Finding nodes

Look things up once, in `init()` or `begin()`, and keep the Box. Every query walks part of the tree.

`find(path)` returns the first node matching a `/`-separated name path. Each segment is searched anywhere below the
previous match, not only among direct children, and it crosses into nested prefab instances. The first segment can
pick a starting point:

| Query | Starts from |
|---|---|
| `"Arm/Hand"` | this node (which also matches itself by name) |
| `"root/Arm"` | the top of this node's tree, following parents to the end |
| `"world/Player"` | the scene root |
| `"global/Music"` | each global tree in turn |
| `"world"` or `"root"` alone | returns that node |

A `node://` prefix is allowed and ignored. Any other scheme is an error, and so is `find("global")` with no path,
which logs `find("global") is ambiguous; use search("global") to list global nodes`.

`search(path)` returns every match. The segments before the last one are resolved like `find()` but stop at prefab
instance boundaries; the last one collects every node with that name below, crossing into instances. Careful with
`root/` here: in `search()` it means the nearest prefab instance root, while in `find()` it means the top of the
whole tree. We know. It's on the list.

`find(uid)` looks up a UID inside this node's prefab instance and doesn't enter nested instances, because their
interiors have their own UID namespace. That's how serialized references resolve.

For types rather than names, use `childrenOfType()` for direct children and `searchType()` for every descendant:

```cpp
for (toast::Box<toast::Node> light : searchType(toast::nodeTypeInfo<renderer::PointLight>())) {
	light->enabled(false);
}
```

All of these take the owner's tree read lock, so they're safe from a tick on a worker thread. `root()` is the
nearest prefab instance root, not the scene; for the scene use `find("world")`.

## Enabling and disabling

`enabled()` is the node's own flag ANDed with the flag it inherits from its parent. Turning a node off with
`enabled(false)` runs `onDisable()` on it and on every descendant that was on, right now, on the calling thread.
Turning it back on runs `onEnable()` the same way. A disabled node skips every tick phase, C++ and Lua alike, and
keeps its place in the tree.

One trap. While an ancestor is disabled, `enabled(value)` does nothing at all, not even store the flag. If you
disable a child inside a disabled parent, the child comes back enabled when the parent does. Set the child's flag
before you disable the parent, or after you re-enable it.

## Making and removing nodes at runtime

`create(type)` makes a child of a reflected type and brings it fully to life before it returns: fresh UID, unique
name, `init()`, `begin()`, `onEnable()`. `spawn(uri)` or `spawn(uid)` does the same with a whole prefab, building it
on the calling thread. Both are safe to call from a tick on a worker, because linking into the tree takes the write
lock. Both only work on nodes in the `root` or `global` state; on anything else they hit `TOAST_NOT_IMPLEMENTED`
and return an empty Box.

```cpp
void Gun::begin() {
	m_flash = spawn("assets://Weapons/MuzzleFlash.tnode").as<renderer::PointLight>();
}
```

A node spawned this frame starts ticking next frame. `create()` and `spawn()` can run on any thread, in the middle of
a phase, so they don't touch the schedule themselves; they flag it, and the owner rebuilds it at the top of its next
`tick()`, before `early_tick`, where nothing is running. The same goes for a dependency added with `addDependsOn()`
outside `init()`. This holds in the shipped game and in the editor's play mode alike.

So the frame a node is spawned, it has run `init()`, `begin()` and `onEnable()`, but none of the tick functions. If
the spawner needs the new node to act in the same frame, call into it directly; don't wait on its `tick()`.

Removing is two steps, on purpose. Only a cached tree can be destroyed, so you park the node first and then destroy
it. The World isn't exported from the engine library, so extensions do both through events:

```cpp
event::send<event::CacheNode>(*doomed);     // detaches it; it becomes its own cached tree
event::send<event::DestroyNode>(*doomed);   // runs destroy(), memory goes next frame
```

Both events are queued and handled in order early in the next frame. They carry a raw `Node*`, so only send them for
a node you know survives until then. The Lua `Node` has no destroy method; @ref scripting_nodes covers what scripts
do instead.

## Dependencies

Ticks run in parallel. Two nodes in the same wave can be on two threads at once, so reading another node's fields
during your tick is only safe if the scheduler knows you do it. You tell it with two calls.

`addDependsOn(other)` says "`other` ticks before me, in every phase". The camera that follows the player depends on
the player. The weapon that reads its holder's aim depends on the holder. The scheduler then never puts the two in
the same wave, and since the dependency finished in an earlier wave, its state is settled by the time you read it.

`interactsWith(other)` is about Lua, not order. Lua interpreters aren't thread-safe, so when your node calls into
another node's script functions, both have to run on the job that owns those interpreters. An interaction makes the
wave planner merge them. It doesn't order the two.

Some dependencies come for free. Calling `parent()` registers one from the parent to you, since reading your parent
is only safe once it has finished. Every Node3D depends on its transform parent from `init()` onwards.

Register dependencies in `init()`. The edge is stored right away, but the schedule only changes when the owner
recomputes it, and `init()` runs before the tree enters the scene, which always recomputes. A cycle is allowed: the
nodes in it become one cluster that ticks serially on one thread. @ref manual_ticking explains how the edges become
waves and what a wave actually costs.

```cpp
void FollowCamera::init() {
	if (auto player = find("world/Player")) {
		m_player = player.as<game::Player>();
		addDependsOn(*player);
	}
}
```

## Prefabs

A prefab is a saved node tree: a `.tnode` file. A level is a prefab, an enemy is a prefab, a door with its frame and
trigger is a prefab. There's no separate scene format.

A prefab can contain instances of other prefabs. An instance is stored as one chunk with an `m_source_prefab` field
pointing at the other file, plus only the fields you changed on its root and an `~override` line for each field you
changed on a node inside it. Its children aren't copied. Edit the enemy prefab and every level that uses it picks up
the change the next time it loads. A prefab that would contain itself, directly or through a chain, is left as an
empty node with the inspector error "Cannot have prefab inside itself".

Inside the editor, nodes that belong to a nested instance are marked as prefab interior, and the editor won't let you
restructure them in place; open the source prefab for that. Their fields are read-only in the Inspector too, so
today the editor only ever writes overrides for an instance's root. The `~override` lines for interior nodes load
fine if you write them by hand, but nothing in the editor produces them yet.

\hood
Instantiation lives in `INodeOwner::instantiate()` (`engine/src/toast/world/node_owner.cpp`). It walks the
prefab's flat chunk list, expands nested instances recursively on the calling thread, then builds every plain node
in parallel on the thread pool (`buildLeaves()`): one pass allocates and deserializes, a second builds the Lua
runtimes, grouped by interpreter so no interpreter is entered twice. `buildTree()` then links parents by UID,
applies Lua variable overrides, turns `Box<T>` fields saved as UIDs back into Boxes, and reconnects signals. A
signal whose name the type no longer has is kept dormant so the next save doesn't lose it.

Each top-level instance, and each instance directly inside it, gets its own script placement group. Nodes of one
group tend to land on one Lua interpreter, which keeps the wave planner from merging unrelated jobs.
\endhood

## Serialization

What gets saved is exactly the set of `[[Reflect]]` fields, by name, with their values. A field marked `ReadOnly`
or `NoSerialize` isn't written or read. The text form looks like this:

```
~format @int = 7

[Turret type=game::Turret]
m_uid @uid = aB3dE5fG7hJ
m_local_enabled @bool = true
position @vec3 = 0 0 2
target @uid = Kx9mN2pQ4rS

[Barrel type=toast::Node3D]
m_uid @uid = Kx9mN2pQ4rS
m_parent @uid = aB3dE5fG7hJ
```

The parent link is a UID, and so is every `Box<T>` field. A reference to a node outside the prefab can't be stored;
it's dropped with a warning when you save. Node names are written with spaces turned into underscores and read back
the other way, so a real underscore in a node name comes back as a space.

When you rename a field, old files still have the old name and the value is silently ignored. When you rename a type,
register an alias with `toast::NodeRegistry::registerAlias("game::OldName", "game::NewName")` so old prefabs keep
loading.

If a prefab names a type that no loaded extension provides, the node loads as a plain `toast::Node` and keeps its
original data, so saving writes it back unchanged. The engine logs one warning per type, naming the extension that
would provide it when it knows, and sends `event::MissingNodeTypes` so the editor can offer to install it.

Shipped games use a binary form of the same data, written by the editor when it bakes the project.
@ref manual_assets and @ref arch_assets cover both formats in detail.

Next: @ref manual_node_choice

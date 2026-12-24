@page manual_world The world

@tableofcontents

The World is the node owner the engine creates at startup. In a shipped game it's the only one: it holds the scene,
runs the tick schedule and loads levels in the background. In the editor it sits next to the editor's own
workspaces, which are owners too. This page is about the World's side of things: how trees get in and out of it, how
you find nodes in it, and how code tells a running game from a level that's only being edited.

The systems around it have pages of their own:

| Page | What's in it |
|---|---|
| @subpage manual_node3d | The coordinate system, local and world transforms, when they're computed, rotations, parenting |
| @subpage manual_math | glm in C++, `vec3`, `quat` and colors in Lua, and how values cross between them |
| @subpage manual_prefabs | The `.tnode` format, instancing, nested prefabs and overrides, missing node types |
| @subpage manual_boxes | `Box<T>`, control blocks, node lifetime and the mistakes people make with it |
| @subpage manual_picking | Ray picking through extension pickers, and volumes that blend settings by distance |

## Owners

Every node belongs to exactly one *owner*, an `INodeOwner`. The owner allocates the node's memory and its control
block, keeps the tree's lock, builds the tick schedule, and frees the node when it's destroyed. Parents don't own their
children; the owner owns all of them.

@dot
digraph owners {
  rankdir=TB; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  reg   [label="owners:: registry\n(the engine ticks every owner)"];
  world [label="World\nPlayMode::play"];
  edit  [label="Edit workspace\nlevel_1.tnode\nPlayMode::editor", style=dashed];
  play  [label="Play workspace\ncopy of level_1\nPlayMode::play or simulate", style=dashed];
  edit2 [label="Edit workspace\ngrunt.tnode", style=dashed];
  reg -> world; reg -> edit; reg -> play; reg -> edit2;
  world -> "root tree (the scene)";
  world -> "global trees";
  world -> "cached trees";
  edit -> play [label="Play copies\nthe tree", style=dotted];
}
@enddot

The dashed owners only exist in the editor. In the player and a shipped game, the World is alone.

Two nodes in different owners live in different universes. They share no schedule and no lock, and a query from one
never finds the other. That's what lets the editor show a level and run a play copy of it at the same moment, and it's
why "the player" in your edit tab and "the player" in the running game are two separate objects.

## Driving the World from an extension

`toast::World` isn't exported from the engine library. Extensions and the editor move trees around with events from
`<toast/world/world_events.hpp>`:

| Event | What it does |
|---|---|
| `event::LoadNode(uid)` | Loads a prefab as a new tree, in the background |
| `event::LoadNodeByURI(uri)` | Same, by asset URI; a URI that doesn't resolve logs `Couldn't load Node ...` |
| `event::SetWorldRoot(node)` | Makes a cached or global tree the scene |
| `event::CacheNode(node)` | Parks a tree (or detaches a child into its own tree) in the cache |
| `event::MakeNodeGlobal(node)` | Moves a cached tree into the global list and starts it |
| `event::AttachNode(node, parent)` | Reparents a node under a node of the scene |
| `event::DestroyNode(node)` | Destroys a cached tree |

You can send them from any thread. They're queued and handled on the main thread at `event::pollEvents()`, which the
engine runs near the start of each frame, before any owner ticks. The World answers with two events of its own:
`event::SceneChanged` when the scene root was replaced, and `event::HierarchyChanged` when nodes were added under a
live tree or the root changed.

\warning The node events carry a raw `Node*`, not a Box. If the node dies between the send and the next frame, the
handler dereferences freed memory. Only send them for nodes you know survive that long.

## The three places a tree can be

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  load [label="load queue\n(background thread)", style=dashed];
  cached [label="cache\nloaded, initialized,\nnot ticking"];
  root [label="root\nthe scene"];
  global [label="global\nsurvives scene swaps"];
  gone [label="freed", shape=plaintext];
  load -> cached [label="next tick"];
  cached -> root [label="SetWorldRoot\nbegin, onEnable"];
  root -> cached [label="CacheNode\nonDisable, end"];
  cached -> global [label="MakeNodeGlobal\nbegin, onEnable"];
  global -> cached [label="CacheNode"];
  cached -> root [label="AttachNode\n(as a child)"];
  cached -> gone [label="DestroyNode\ndestroy()"];
}
@enddot

There's at most one root, the current scene. There can be any number of global trees, which tick alongside the scene
and survive a root swap; that's where music, a HUD or a save manager lives. The cache holds trees that are loaded and
past `init()` but not live. They don't tick, their transforms aren't synced, and swapping one in costs only `begin()`
and `onEnable()`, which makes the cache the place to preload the next level.

Every move between places runs the lifecycle functions the move implies and recomputes the tick schedule.

### Loading

`LoadNode` hands the work to a background thread: it loads the prefab asset, instantiates it (fanning the plain nodes
out to the thread pool) and runs `init()` over the new tree. The finished tree goes on a load queue. At the start of
the next `World::tick()` it moves into the cache. If the World has no root yet, it becomes the root and the log
says `Auto-activating first loaded scene ...`. That's how the first level comes up: the engine loads
`gameplay.init_scene` (the **Start scene** slot on the Game page of Project Settings) and the empty World adopts it.

Because `init()` runs on the loader thread, it must not touch other trees. It may look around its own tree and
register dependencies, which is exactly what it's for. A prefab that fails to load logs `Couldn't load Node <uid>`,
and one that loads but won't build logs `Failed to instantiate Node <uid>`; either way nothing reaches the cache.
@ref manual_prefabs covers instantiation step by step.

### Swapping scenes

The swap rule is that the old root takes the new root's old place. If the new root came from the cache, the old one
goes back into the cache and gets `onDisable()` and `end()`. If the new root came from the global list, the old root
becomes global and keeps running.

To replace a level and free the old one, park it first and destroy it, then load the next one. With no root left, the
new level becomes the root as soon as it finishes loading:

```cpp
toast::Box<toast::Node> old_root = find("world");
event::send<event::CacheNode>(*old_root);
event::send<event::DestroyNode>(*old_root);
event::send<event::LoadNodeByURI>(std::string("assets://levels/level_2.tnode"));
```

For a swap without a loading pause, load the next level early (it sits in the cache), then send `SetWorldRoot` for it
when the player reaches the door. The old scene drops into the cache in the same step, and you destroy it whenever you
like. There's no loading screen helper; between the cache and the swap you have what you need to build one.

### Destroying

Only cached trees can be destroyed. Anything else is refused with
`Only cached nodes can be destroyed, <name> (<uid>) is still in use`. To remove one node from a live scene, cache it
first; caching a child detaches it into a tree of its own.

Destroy is two-step on purpose. `DestroyNode` marks the subtree as dying (the scheduler skips it from then on), turns
it off and runs `destroy()` top-down before queueing it. The memory is freed at the start of the next
`World::tick()`, on the main thread, before any phase runs. So nothing can be ticking a node while it's deleted, and a
Box that existed when your tick started can't go stale halfway through it. @ref manual_boxes follows a node's control
block through all of this.

### Attaching

`AttachNode` moves a node under a parent in the scene. The node can come from the cache (it gets `begin()` and
`onEnable()`), from the global list, or from elsewhere in the scene (its lifecycle isn't replayed). The parent must be
in the scene; otherwise the World logs `You can only move a node into one that is on the root` and does nothing.

Moved Node3Ds switch to their new transform parent and keep their *local* transform, so a node jumps if the new
parent is somewhere else. That's what you want when a sword snaps into a hand socket. When you want the opposite, an
object that keeps its world pose while changing parents, @ref manual_node3d shows how to compute the new local values.

## Finding nodes

The query functions are on `Node` and documented in @ref manual_nodes, which covers `find()`, `search()`, `find(uid)`,
`childrenOfType()` and `searchType()`. A few World-level facts round them out.

The `world` and `global` prefixes in a query refer to this owner's root and global trees, so a node in a cached tree
can still find things in the live scene. All queries take the owner's tree read lock, so they work from ticks on
worker threads; they can't see a tree being built on a loader thread until it lands in the cache.

\note The editor's workspaces (edit and play alike) use the same path syntax and the same walk as the World, so a
script's lookups behave the same in the editor and in the shipped game. Two differences come from the workspace
having one tree: `world/...` and `root/...` both start at the workspace root, and there are no global trees, so
`global/...` finds nothing there.

There's no index by name or type. Every query walks nodes, and `searchType()` on the scene root walks the whole
scene. Look things up once, in `init()` or `begin()`, and keep the Box.

## Dependencies and the schedule

The World rebuilds its tick schedule whenever the tree changes shape: a load lands, a tree moves between places, a
node is destroyed. Changes that can happen from any thread in the middle of a phase only set a flag, and the World
rebuilds at the top of its next `tick()`, before `early_tick`, where nothing is running. That covers nodes made with
`create()` or `spawn()`, and dependencies added or removed with `addDependsOn()` and `removeDependsOn()` at any time.
So a dependency you add in `begin()` or in a tick takes effect from the next frame. Play workspaces in the editor work
the same way. @ref manual_ticking explains what the schedule is.

## The editor's owners

The editor never ticks the World's scene while you're editing. Each open prefab has an edit workspace, a separate
owner with its own tree, and pressing Play builds a play workspace from it: another owner with a copy of the tree, its
own schedule and its own tree lock. They behave like the World in the ways that matter to gameplay code, with one
difference worth knowing: a play workspace waits for its first active tick before running `begin()`, so a tab in the
background doesn't start. @ref editor_manual_play covers playing from the user's side.

@image html world_editor_owners.svg "Playing HeadquartersBaked: the tab bar (1) lists the edit workspaces, and the play controls (2) start and stop the play copy"

An edit workspace still runs `load()`, `init()` and `begin()` on the level, because the level has to look right while
you edit it: lights find their targets, scripts set up their visuals. It doesn't run the per-frame phases, and node
event listeners are muted while editing.

### participatesIn: should I draw this, feed it input, tick it?

If your extension iterates nodes for rendering or input, check `node.participatesIn(NodeOwnerParticipation::render)` (or
`runtime_input`, `gameplay_tick`) rather than assuming every owner's nodes are live:

| `NodeOwnerParticipation` | Ask it before you |
|---|---|
| `render` | draw the node |
| `runtime_input` | feed it gameplay input |
| `gameplay_tick` | run gameplay logic for it from your own system |

The World always says yes. Workspaces that aren't the active one say no, so a renderer that draws everything it finds
doesn't draw three copies of the level when three tabs are open. A node with no owner says no.

### playMode: is this a running game?

Gameplay code has the opposite question: "is this tree a running game at all?" The editor runs `load`, `init` and
`begin` on a level while you're only editing it, so a node that starts music or spawns enemies in `begin()` asks
`playMode()` first:

```cpp
void Spawner::begin() {
    if (playMode() == toast::PlayMode::editor) {
        return;    // an edit tab: the designer is placing us, not playing
    }
    spawnWave(1);
}
```

| `PlayMode` | Owner |
|---|---|
| `editor` | An edit workspace |
| `play` | The World (player, shipped game), or a play workspace started with Play (F5, F6) |
| `simulate` | A play workspace started with Simulate (Shift+F5) |

It comes from the owner (`INodeOwner::playMode()`), is fixed for the owner's life and doesn't change on pause. A
custom owner returns `play` unless it overrides it, and a node with no owner returns `play`. Lua scripts ask the same
thing with `self:playMode()` and compare against `PlayMode.editor` (@ref scripting_overview_globals).

`playMode()` is per tree. For the per-process question "is this a shipped build?", C++ has `isPackedGame()`.

Next: @ref manual_node3d

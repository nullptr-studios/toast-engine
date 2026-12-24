@page tutorial_renderer_opengl_scene Reading the world from a renderer

@tableofcontents

A renderer has to answer one question every frame: what's in the world, and
where? This page is about how the tutorial renderers answer it, and about the
rules that make the answer safe. It applies to every renderer in the series;
they all share `scene.hpp` and `scene.cpp`.

If you haven't, read @ref manual_nodes and @ref manual_ticking first. This
page assumes you know what an owner and a Box are.

## Why the renderer keeps its own list

The obvious approach is to walk the world: start at the root, visit every
node, draw the ones that are cubes. An extension can't do that:

- `toast::World` isn't exported to extensions. Its functions live in the engine
  and aren't marked `TOAST_API`.
- `INodeOwner::forEachNode` is protected. An owner (the World, an editor
  workspace) keeps its node set to itself.
- Walking children from a known node works (`childrenSnapshot()`), but you
  need a node to start from.

And even if it could, walking every node every frame to find the few a
renderer cares about is wasted work. So the renderer turns it around: it
defines the node types it knows how to draw, and each of them tells the
renderer when it enters and leaves a world.

\htmlonly
<pre class="mermaid">
flowchart LR
  subgraph World["Any owner"]
    C1["Cube"]
    C2["Cube"]
    K["Camera"]
    O["other nodes"]
  end
  C1 -->|"init(): track"| L["g_cubes<br/>(Box#lt;Node#gt; list)"]
  C2 -->|"init(): track"| L
  K -->|"init(): track"| M["g_cameras"]
  L -->|"every frame: gatherScene()"| F["SceneFrame<br/>copy: matrices, colors, camera"]
  M --> F
  F --> R["draw"]
</pre>
\endhtmlonly

mafia-voxels does the same with its mesh, light and camera nodes. A renderer
that wants to draw node types from other extensions can offer them a
registration service instead: "call `addMesh(box)` from your `init()`".

## The list

@snippet renderer_opengl/src/glr/scene.cpp scene_registry

### Which thread runs init and destroy

From the node lifecycle table in `toast/world/node.hpp`:

| Function | When | Thread |
|----------|------|--------|
| `init()` | once the whole prefab tree is built, parents first | **loader thread** when a scene loads in the background |
| `destroy()` | from `World::destroyNode()` | main thread |

Scenes and prefabs can load on a loader thread while the main thread keeps
drawing frames. So `track()` can run on one thread while `gatherScene()` runs
on another, and the lists need a mutex. It's held for a few microseconds per
frame, never across a draw.

\hood
Registering in `begin()` and leaving in `end()` would also work. Both run on
the main thread, so the mutex could go. We use `init()`/`destroy()` so the
list follows the node's whole lifetime, cached time included, and the state
check in `drawable()` stays the one place that decides what's on screen.
\endhood

### Boxes, not pointers

The list holds `toast::Box<toast::Node>`, the engine's weak handle, rather
than `Cube*`. A node's memory is freed a frame after `destroy()`, and usually
we've already removed it by then. But there are paths where a node is freed
without our `destroy()` running on it, such as an owner being torn down
wholesale. A raw pointer would dangle; a Box reads `exists() == false`, and
`gatherScene()` drops those entries first thing.

`std::erase(list, node.box())` works because Boxes compare by the node they
point at.

## Which nodes to draw

Being in the list doesn't mean being visible. `drawable()` decides:

@snippet renderer_opengl/src/glr/scene.cpp scene_filter

| Check | Why |
|-------|-----|
| `node.owner() == only` | In the editor several workspaces (scenes, prefabs) are open at once, each its own owner. Without this, every open workspace would draw on top of each other. The game passes null: draw every owner. |
| `state()` is `root` or `global` | `cached` trees are loaded but off stage, `loading` ones are still being built on another thread, `destroy` ones are on their way out. Only the active scene (`root`) and the trees that live beside it (`global`) are on screen. |
| `enabled()` | Disabled nodes (or nodes under a disabled parent) aren't drawn. |
| `participatesIn(NodeOwnerParticipation::render)` | Participation is set per owner: an owner can take part in gameplay ticks or input without being drawn, or the other way round. A renderer should respect it. |

\hood
`NodeState` has six values: `null` (just allocated), `root`, `cached`,
`global`, `loading` and `destroy`. Only `root` and `global` tick, and those
are the two we draw. If your game swaps scenes by moving trees in and out of
the cache, this filter is what makes the old scene vanish the frame it's
parked.
\endhood

## The gather

@snippet renderer_opengl/src/glr/scene.cpp scene_gather

Everything we need is copied into a `SceneFrame`: one `BoxInstance` (world
matrix and color) per cube, and the first camera that passes the filter.
After this function returns the renderer never touches a node again that
frame. That's the single most useful rule for a renderer: **copy out, then
draw from the copy.** The world can change, nodes can be destroyed, a loader
thread can add more, and the draw doesn't care.

"First camera" means first in the list, which is roughly creation order. A
real renderer would let the game pick (a `current` flag on the camera, or a
service the game calls). For a tutorial, one camera per scene is enough.

## Locks: what you need and what you don't

The engine has a tree lock per owner (`toast::TreeReadLock`) and you'll see it
in renderer code like mafia-voxels'. Our gather doesn't take it. Here's why
that's correct, and when you would need it.

The tree lock guards the **links** between nodes: parent pointers and child
lists, which change when nodes are created, destroyed or moved under a new
parent, possibly on another thread. It does *not* guard a node's fields.

Our gather never follows a link. It reads fields (`getWorldTransform()`,
`color`, `world_position`, `fov`...) of nodes it already holds, so the lock
wouldn't protect anything it does.

What makes reading those fields safe is *when* we read them. We gather in the
extension's `tick`, which runs after every owner has finished its tick phases,
so no worker thread is writing node fields at that moment. A loader thread
might be building a new tree, but those nodes are in the `loading` state and
the filter skips them.

If you need to walk the tree (draw a node's children, find the camera under a
"Player" node), take the lock or use the snapshot:

```cpp
// copies the child list under the tree read lock; safe to iterate afterwards
for (const toast::Box<toast::Node>& child : node.childrenSnapshot()) {
    if (child.exists()) {
        // ...
    }
}

// or hold the lock across a longer walk
{
    const toast::TreeReadLock lock(owner);
    for (const toast::Box<toast::Node>& child : node.children()) {
        // children() is the live list; only safe while the lock is held
    }
}
```

The editor renderer (@ref tutorial_renderer_editor) does exactly that to skip
a hidden node's whole subtree.

\warning Don't call `Node::parent()` from a renderer to walk upwards. It
takes the lock, but it also registers a tick dependency (the caller ticks
after the parent), which is what node code wants and a renderer doesn't.

## Transform timing {#tutorial_renderer_opengl_scene_timing}

`Node3D` keeps two views of its transform: local fields (`position`,
`rotation`, `scale`) and world fields (`world_position`, ...), plus the
matrices. Writing either doesn't update the other straight away. The owner
*syncs* every Node3D once per frame, parents first, **between the nodes'
`earlyTick` and `tick`**. `getWorldTransform()` returns the matrix as of that
sync.

\htmlonly
<pre class="mermaid">
sequenceDiagram
  participant N as Node code
  participant S as Transform sync
  participant R as Renderer tick
  Note over N,R: frame N
  N->>N: earlyTick (moves set here...)
  S->>S: sync: matrices updated
  N->>N: tick (moves set here...)
  N->>N: lateTick
  R->>R: draw with the matrices from this frame's sync
  Note over N,R: frame N+1
  S->>S: sync (...tick moves land here)
  R->>R: draw
</pre>
\endhtmlonly

So a node moved in `earlyTick` is drawn in its new place the same frame, and
a node moved in `tick` or `lateTick` one frame later. Most of the time that's
invisible. It shows when something follows something else: a camera that
copies a player's position in its own `tick` reads the player's world
position from this frame's sync, and is consistent with what's drawn.

The camera is read differently from cubes: we take `world_position` and
`world_rotation` (fields) rather than its matrix. Those are also refreshed by
the sync, but if a script writes `world_position` directly in `tick`, the
field is fresh while cubes' matrices are a frame old. If that matters, read
the camera's matrix too and decompose it, or move the camera in `earlyTick`.

## What a renderer can't see

The tracked list has one real limit: the renderer sees only the types it
defines. Our renderer draws `glr.Cube` and nothing else, so a mesh node from
another extension is invisible to it. If you want other extensions' nodes drawn,
give them a way in: a service with `add(box)`/`remove(box)` they call from
their own `init()` and `destroy()`, plus whatever data you need to draw them.

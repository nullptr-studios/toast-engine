@page tutorial_renderer_opengl_scene Reading the world from a renderer

@tableofcontents

In @ref tutorial_renderer_opengl we made two lists, one for cubes and one for
cameras, and copied them once per frame. This page looks at that code more closely.
Come here when you want to draw your own node types, or when a node shows up that
shouldn't be there.

All the renderer tutorials share this part. `scene.hpp` and `scene.cpp` are nearly
the same file in each of them.

You should know what an owner and a Box are. If you don't, read @ref manual_nodes first.

## Keeping a list

It would be nice to start at the root of the world and visit every node, but
extensions can't. `toast::World` isn't available to them, and an owner keeps its set of
nodes private. You also wouldn't want to: most nodes in a game have nothing to draw, and
visiting all of them every frame takes time.

So the nodes come to us. Each one adds itself to a list in `init()` and leaves in
`destroy()`:

@snippet renderer_opengl/src/glr/scene.cpp scene_registry

mafia-voxels finds its meshes and lights in the same way.

The mutex is there because of `init()`. When a scene loads in the background, `init()`
runs on the loader thread, and it could add a cube in the middle of our loop. `destroy()`
always runs on the main thread.

The lists hold a `toast::Box` for each node. Most of the time a node removes itself before
its memory goes away, but if a whole owner is torn down at once, `destroy()` may never run.
A Box can tell you that with `exists()`. A pointer can't.

\hood
We could also register in `begin()` and leave in `end()`. Both run on the main thread, so
the mutex wouldn't be needed. The downside is that the list would then depend on what state
a node is in, and we'd rather have that decision in a single place, which is the function
below.
\endhood

## Deciding what to draw

@snippet renderer_opengl/src/glr/scene.cpp scene_filter

The first check is about the editor. Every scene and prefab you have open there is an owner
of its own, and they all exist at the same time. Without it, they'd be drawn on top of each
other. A game passes null and draws them all.

Next is the state. A node can be in memory without being on the screen: a scene that's still
loading, for example, or one that's cached so you can return to it quickly. The trees you want
to see are the current scene, `root`, and whatever lives next to it, `global`.

`enabled()` is false when the node or any of its parents is disabled. And `participatesIn()`
asks the owner if it wants to be drawn at all, since an owner can run game logic with nothing
to show.

If a cube of yours is missing, put a breakpoint in this function. It's nearly always one of
these four.

## Copying first, drawing later

@snippet renderer_opengl/src/glr/scene.cpp scene_gather

We only hold the mutex while we copy. That takes a few microseconds, so nobody waits for us to finish drawing.

The first camera that passes the filter is the one we use. In a game with several cameras
you'll want a say in that. A `current` field on the camera is enough: set it from a script and
check it in the second loop.

## Do I need a tree lock?

If you've read other renderers, you may have seen `toast::TreeReadLock` and wondered why it isn't
here.

That lock protects the links between nodes, meaning who is whose parent. We never follow one. We only
read fields from nodes that are already in our list, and our `tick()` runs after all nodes have
finished theirs, so nobody is writing to those fields.

You do need it when you go from a node to its children. The easy way is `childrenSnapshot()`, which
takes the lock for you and returns a copy:

```cpp
for (const toast::Box<toast::Node>& child : node.childrenSnapshot()) {
    if (child.exists()) {
        // ...
    }
}
```

For a longer walk, take the lock once and use `children()`:

```cpp
const toast::TreeReadLock lock(owner);
for (const toast::Box<toast::Node>& child : node.children()) {
    // the list can't change until the lock is released
}
```

@ref tutorial_renderer_editor does the first one to hide a node together with all of its children.

\warning Stay away from `Node::parent()` in a renderer. Besides returning the parent, it makes the caller
tick after it. That's handy inside a node and makes no sense outside one.

## When transforms update {#tutorial_renderer_opengl_scene_timing}

Changing `position` doesn't change the world matrix right away. The engine updates every matrix once
per frame, parents before children, after the nodes' `earlyTick()` and before their `tick()`.

\htmlonly
<pre class="mermaid">
sequenceDiagram
  participant N as Nodes
  participant T as World matrices
  participant R as Our renderer
  N->>N: earlyTick()
  N->>T: update
  N->>N: tick(), lateTick()
  T->>R: tick(): copy and draw
</pre>
\endhtmlonly

A node that moves in `earlyTick()` is drawn at its new position in the same frame. If it moves in
`tick()`, you'll see it one frame later. That's rarely noticeable, except when two things are supposed
to stay together, such as a camera following a car. If one of them seems to shake, check that both
move in the same function.

Our camera has a small trap of its own. `gatherScene()` reads its `world_position` directly, not
its matrix, so a script that writes `world_position` in `tick()` moves the camera a frame
before it moves any cubes. Move cameras in `earlyTick()` and you won't run into it.

## Drawing nodes from other extensions

Our renderer only knows about `glr::Cube`. A mesh node from somebody else's extension never joins the
list, so it isn't drawn.

To let others in, offer a service with something like `addMesh()` and `removeMesh()`, and have their
nodes call it from `init()` and `destroy()`. @ref tutorial_extension shows how to write a service.

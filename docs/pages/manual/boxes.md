@page manual_boxes Boxes, handles and control boxes

@tableofcontents

A `toast::Box<T>` is how you refer to a node you don't own. Every node is owned by a node owner (the World, or one
of the editor's workspaces), and nodes die whenever gameplay decides: an enemy is killed, a level is unloaded, a
pickup is collected. A raw `Node*` held by anything else would dangle the moment that happens. A Box doesn't. It
notices.

This page explains what a Box is made of, what it promises and what it doesn't, and the mistakes people make with
it. @ref manual_nodes has the short version. The code is `engine/src/toast/world/box.hpp`, `box.inl` and
`control_box.hpp`.

## What a Box is

A Box is one pointer, to the node's *control block* (`toast::_detail::ControlBox`). The block is 16 bytes: an atomic
reference count and a pointer to the node.

@dot
digraph box_layout {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  subgraph cluster_owner { label="INodeOwner (the World)"; fontname=Helvetica; fontsize=10;
    set [label="std::unordered_set of ControlBox\n(stored by value, addresses never move)", shape=box3d];
    cb  [label="ControlBox\nref_count = 3\nnode = 0x...", style=filled, fillcolor="#fde2e1"];
    set -> cb [style=dotted, arrowhead=none];
  }
  n   [label="Enemy node\n(its own m_box)"];
  b1  [label="Box in Turret::target"];
  b2  [label="Box in a Lua handle"];
  cb -> n [label="node"];
  n -> cb [label="m_box"];
  b1 -> cb;
  b2 -> cb;
}
@enddot

Every node gets one block when its owner allocates it, and the node's own `m_box` is the first reference, so the
count starts at 1. `node.box()` copies that Box. Copying a Box does one relaxed atomic increment; destroying one does
an acquire-release decrement. Dereferencing does no atomics at all: it reads the block's node pointer.

The important part is what a Box *doesn't* do. It never keeps a node alive, and it never frees anything. The count
only decides when the 16-byte block can go. The node dies when the World destroys it, whatever Boxes point at it.

So a Box is closer to a `std::weak_ptr` than a `std::shared_ptr`, minus the cost of `lock()`.

## The lifetime of a control block

@htmlonly<pre class="mermaid">
stateDiagram-v2
  direction LR
  [*] --> Live: owner allocates node<br/>block created, count 1
  Live --> Live: Boxes copied and dropped
  Live --> Tombstone: node deleted<br/>block.node = null
  Tombstone --> [*]: owner's reap finds count 0
  Live --> Graveyard: owner destroyed<br/>while Boxes remain
  Tombstone --> Graveyard: owner destroyed<br/>while Boxes remain
  Graveyard --> [*]: engine's per-frame reap<br/>finds count 0
</pre>@endhtmlonly

When the World destroys a node, it calls the node's destructor through the type's generated destroyer (so the
extension that allocated it frees it), then sets the block's node pointer to null. From that moment every Box to it
answers `exists() == false`. The block itself stays as a *tombstone* until a reap finds its count at zero. The World
reaps at the start of every `World::tick()`.

If the owner itself goes away while Boxes still point at its blocks (an extension keeps a Box in a static, the World is
torn down for an extension hot reload), those blocks are moved, without relocating, into a process-wide graveyard.
The engine empties the graveyard once a frame, at the end of `Engine::tick()`, as the last Boxes go. A held Box can
never dangle, whatever order things die in.

### When nodes are actually freed

Destroying is two-step. `event::DestroyNode` is handled when events are polled near the start of a frame: it runs
`destroy()` on the subtree and queues it. The memory goes at the start of the next `World::tick()` (later in that
same frame), on the main thread, before any phase runs:

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant G as Gameplay (frame N)
  participant W as World (main thread)
  participant B as Your Box
  G->>W: send CacheNode, DestroyNode
  Note over W: frame N+1, pollEvents
  W->>W: cache: onDisable, end
  W->>W: destroy(): scheduler skips the subtree from now on
  B->>B: exists() still true (extensions' earlyTick sees this)
  Note over W: frame N+1, start of World::tick()
  W->>W: delete nodes, set block.node = null
  B->>B: exists() is false
  W->>W: reap tombstones with count 0
  Note over W: then the frame's phases run
</pre>@endhtmlonly

That gives the rule the whole engine relies on: **a Box that exists when your tick starts stays valid until your tick
ends.** Nothing frees a node while a phase is running. You check once at the top and use it freely after.

## The API

| Member | What it does |
|---|---|
| `Box<T>()`, `Box<T>(nullptr)` | An empty Box. `return nullptr;` works for functions returning a Box |
| `Box<T>(const T*)`, `Box<T>(const T&)` | A Box to a node. A node the owner didn't allocate (built with `new`) gives an empty Box |
| `node.box()` | A `Box<Node>` to this node. The usual way to get one |
| `exists()`, `explicit operator bool` | True while the Box points at a live node |
| `->`, `*`, conversion to `T&` | The node. **Asserts** on an empty or dead Box |
| `as<U>()` | A `Box<U>` to the same node if it is a `U`, otherwise empty |
| Upcast | `Box<Node3D>` converts to `Box<Node>` implicitly |
| `==`, `<=>` | Compare control blocks. Two Boxes to one node are equal; empty Boxes sort first |
| `rid()` | The control block's address as an integer. Still valid on a dead Box. **Undefined on an empty one** |
| `std::hash<Box<T>>` | Hashes `rid()`, so Boxes key `std::unordered_map` and `std::unordered_set` |
| `std::format` / log macros | `name (uid)`, or `(empty node)` |

### Casting

Upcasts are free and implicit. Downcasts go through `as<U>()`:

```cpp
void Trap::onTouched(toast::Box<toast::Node> other) {
	if (auto player = other.as<game::Player>()) {
		player->damage(10);
	}
}
```

`as<U>()` checks the real type through the node's `NodeInfo` when `U` is a reflected node type. That works across
extension boundaries, where `dynamic_cast` can fail because each DLL has its own RTTI. For a type without reflection
it falls back to `dynamic_cast`. A dead or empty Box gives an empty result. `U` has to derive from `T`, so you can
narrow but not cast sideways.

`reflect_cast<U>(Node*)` is the same check for raw pointers, for the rare place you have one.

Don't `static_cast` a Box's node to a type you merely hope it is. The Box's own `->` is already a `static_cast` to `T`,
which is why `T` must be right; only `as<U>()` checks.

### Constness

A `const Box<T>` gives you a `const T*`. That's the C++ rule applied consistently, and it surprises people in two
spots:

```cpp
for (const auto& child : children()) {
	child->enabled(false);            // error: child is const Box<Node>, so the node is const
}
for (toast::Box<toast::Node> child : children()) {
	child->enabled(false);            // fine: a copy, one atomic increment each
}

auto later = [target = m_target]() { target->lookAt({0, 0, 0}); };          // error: captures are const
auto later2 = [target = m_target]() mutable { target->lookAt({0, 0, 0}); }; // fine
```

`Node3D`'s transform fields are `mutable`, so you can read and even assign them through a const Box. That's for the
sync's benefit. Don't lean on it in gameplay code.

## Box, raw pointer, UID or rid?

There are four ways to name a node, and each has one job:

| Use | For | Not for |
|---|---|---|
| `Box<T>` | Anything you keep past the current call: members, containers, captures, events you queue | Nothing; it's the default |
| `Node*` / `Node&` | A parameter for the duration of a call | Storing. It dangles after a destroy |
| `UID` (`uid()`) | Save files, and identifying a node inside its own prefab | Run-time identity. Two instances of a prefab share UIDs |
| `rid()` | Debug output, a cheap integer key while you also hold the Box | Saving, or as a key without the Box. A freed block's address can be reused by a later node |

And for assets, there's `assets::Handle<T>`, which looks similar and isn't. A Handle *does* keep its asset in the
cache: the asset can only be swept once no Handle references it (@ref manual_assets). A Box keeps nothing alive. Nodes
are owned by their tree, assets by their users.

| | `Box<T>` | `assets::Handle<T>` |
|---|---|---|
| Points at | a node | an asset |
| Keeps it alive | no | yes, until the next sweep after the last Handle goes |
| Empty but meaningful | no; empty is empty | yes; can carry a UID for a file that didn't load |
| Compares by | control block | UID |
| Saved as | the node's UID, same prefab only | the asset's UID |
| Copy cost | one atomic increment | one atomic increment and a string copy |

## Boxes as reflected fields

A reflected `Box<T>` field is a node reference that the editor and the prefab system understand:

```cpp
class [[ToastNode]] GAME_API Turret : public toast::Node3D {
public:
	[[Reflect]]
	toast::Box<toast::Node3D> target;    // inspector: a node picker filtered to Node3D

	void tick() {
		if (target.exists()) {
			lookAt(target->world_position);
		}
	}
};
```

The inspector shows a node slot that only accepts a `T` or a subclass. Saving writes the target's UID; loading turns
it back into a Box once the whole tree exists (so it's empty in `load()` and set by `init()`). The target has to be
in the same prefab. A reference to a node outside the file being saved is dropped with a warning
(@ref manual_prefabs). The field isn't cleared when the target dies; it goes dead, and saving a dead reference writes
nothing.

Remember the threading rule for reading the target: you need `addDependsOn(*target)` in `init()` before you read its
fields from a tick (@ref manual_ticking). The Box keeps you from crashing; it doesn't keep you from reading a value
that another thread is writing.

## From Lua

Lua never sees a Box directly. A node handle in a script (`self:find("Door")`, a signal argument, a node field) is a
`NodeProxy`, which wraps a `Box<Node>`. The same rules show up with Lua manners:

| C++ | Lua |
|---|---|
| `box.exists()` | `node:exists()`, the one method that's safe on a dead handle |
| dereferencing a dead Box asserts | anything else on a dead handle raises `node reference is dead` |
| empty `Box<T>` field | reads as `nil` |
| assigning to a `Box<T>` field | a live handle of the right type, or `nil` to clear it |
| `as<U>()` | not needed: handles are untyped, and fields and methods resolve against the node's real type. `searchType(Light)` filters by type |

Assigning a dead handle raises `assigned Node is dead`, and a handle of the wrong type raises
`expected Box<T>, got U`. @ref scripting_nodes has the full table.

## Threading

| Operation | Thread-safe? |
|---|---|
| Copying or destroying different Box objects that point at the same node, from many threads | Yes. The count is atomic |
| Two threads assigning to *the same* Box variable | No. A Box is a plain pointer plus a count; guard it like any variable |
| `exists()` during a tick phase | Yes, and the answer holds until the phase ends |
| `exists()` from your own thread outside the World's schedule | The read is fine, the answer isn't: the node can be freed right after |
| Dereferencing from your own thread | Don't. Nodes belong to the tick schedule |

`exists()` is a plain read of a pointer with no synchronization. It's reliable inside the schedule because the World
only frees nodes at the start of `World::tick()`, when no phase is running. A background job that runs across frames
has no such guarantee. Give it copies of the data it needs, not Boxes to read from.

## Mistakes we've seen

**Storing `Node*`.** It works until the first time something is destroyed while you hold it, then it crashes far away
from the cause. Store a Box.

**Not checking a Box you held across frames.** A Box from last frame can be dead now. `if (!m_target) return;` at
the top of the tick.

**Checking too late.** `if (target.exists())` inside a loop that already dereferenced it doesn't help. Check before
the first `->`.

**A null pointer into the constructor.** `Box<Node>(static_cast<Node*>(nullptr))` crashes: the pointer constructor
reads the node's own Box without checking for null, even though its comment says null is allowed. Only the
`nullptr` literal goes to the empty-Box overload. Check the pointer first.

**An empty Box as a map key.** Hashing and `rid()` read the control block, and an empty Box has none. Dead Boxes are
fine as keys (that's the point of `rid()` surviving death); empty ones aren't.

**Keeping rids instead of Boxes.** Once a node is freed and its block reaped, a new node can get the same address and
so the same `rid()`. A map keyed by `rid()` integers can then hand you the wrong node. Key by Box; while the Box is in
the map, its block can't be reaped, so the address can't be reused.

**Boxes in statics across a hot reload.** When an extension reloads, the engine stashes the scene, destroys the World
and loads the scene back into a new one. Every Box you held now points at a block in the graveyard and reads dead.
The new nodes have the same UIDs and different rids. Look them up again after `HierarchyChanged` or `SceneChanged`.

**Sending a world event with a node that might die.** `event::CacheNode`, `DestroyNode` and friends carry a raw
`Node*` and are handled next frame. If the node is destroyed in between, the handler reads freed memory. Only send
them for nodes you know survive that long (@ref manual_world).

**Reading another node's data through a Box without a dependency.** The Box is valid; the data may be halfway through
being written by a tick on another thread. Add the dependency.

Next: @ref manual_picking

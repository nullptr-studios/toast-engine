@page tutorial_node_type 4. A new node type

@tableofcontents

Nodes are what scenes are made of, and a node type is the most common thing a
game adds in C++. This tutorial writes **Follower**: a node that walks towards a
target node, stops at a set distance, turns to face where it's going, and fires
a signal when it arrives. Along the way it uses every feature a node type
usually needs:

- inspector fields with units, ranges and a read-only value
- a node reference you drag in from the Hierarchy
- an inspector button that calls a C++ function
- a signal that scripts and the editor can connect to
- an inspector warning when something is set up wrong
- a tick dependency, so reading another node from a worker thread is safe
- debug drawing you can see in the viewport

The finished extension is `docs/examples/node_type/`. It builds like the one in
@ref tutorial_engine_extension; this page only covers the node.

@image html tutorial_follower_result.svg "The finished Follower in Coin Rush, on its way to the player. The capsule is a MeshNode child of the Follower and the blue sphere around it (1) is the stop distance; the yellow debug arrow (2) points at the player cube and turns green on arrival. The Follower card (3) shows the fields from Step 2, with Distance (4) counting down. Speed is turned down to 0.2 here so there's time to look at it"

## How a node type is put together

You write an ordinary C++ class deriving from `toast::Node` or one of its
subclasses, and mark it and its members with attributes. At build time the
reflection generator reads your headers and writes registration code, which
runs when the extension loads. The editor reads the same data to draw the inspector
and to offer the type in **Add**; the Lua side reads it to expose fields and
methods to scripts.

@dot
digraph nodetype {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [fontname=Helvetica, fontsize=9, color="#888888", fontcolor="#aaaaaa"];
  hpp [label="follower.hpp\n[[ToastNode]] class\n[[Reflect]] fields and methods\nSignal members\ninit/tick/destroy by name"];
  gen [label="reflection generator\n(runs during xmake build)", shape=ellipse, fillcolor="#203a20"];
  reg [label="generated registration\nNodeInfo: fields, methods,\nsignals, tick functions"];
  json [label="reflect.json"];
  stubs [label="types.d.lua"];
  engine [label="Engine\nNodeRegistry, scheduler,\nprefab loader, Lua", shape=ellipse, fillcolor="#3a2020"];
  editor [label="Editor\nAdd menu, Inspector,\nSignals panel", shape=ellipse, fillcolor="#20303a"];
  ide [label="Your Lua editor", shape=ellipse];
  hpp -> gen; gen -> reg; gen -> json; gen -> stubs;
  reg -> engine [label="on extension load"];
  json -> editor; stubs -> ide;
}
@enddot

Which base class to start from:

| Base | Has | Use for |
|---|---|---|
| `toast::Node` | A name, children, scripts, enabled flag | Logic with no place in the world: a game mode, a spawner's timer, a state machine |
| `toast::Node3D` | All that, plus position, rotation, scale and world transforms | Anything that exists somewhere: characters, pickups, cameras, lights |
| An extension's node (`MeshNode`, a physics body) | Whatever that type has | Specializing another extension's node. Your extension must list that one as a dependency |

Follower moves, so it's a `Node3D`. @ref manual_node_choice goes into the
choice in more depth, including when a Lua script on a plain node is enough and
you don't need a type at all.

## Step 1: the class

`src/follow/follower.hpp`, whole:

@snippet node_type/src/follow/follower.hpp class

The class attribute `[[ToastNode, Icon("PathFollow"), Color("Blue")]]` is what
makes it a node type. `Icon` is a [Lucide](https://lucide.dev/icons/) name shown
in the Hierarchy and the Add menu, and `Color` tints it. The export macro
(`FOLLOW_API`) goes between `class` and the name; the generated code lives in
another translation unit and needs it.

The type's name in scenes and in Lua is the class name, `Follower`. Its full
name, used in saved scenes, includes the namespace: `follow::Follower`. Renaming
the class or the namespace orphans every saved instance: it loads as a plain
`toast::Node` that keeps its saved data (so saving doesn't lose it) but does
nothing. If you must rename, register the old name as an alias
from your extension's `init`:
`toast::NodeRegistry::registerAlias("follow::Follower", "follow::Walker")`.

## Step 2: fields

@snippet node_type/src/follow/follower.hpp fields

Every `[[Reflect]]` member is saved in the scene, shown in the inspector and
readable and writable from Lua as `self.speed`. The doc comment above each
(`///`) becomes its tooltip. The attributes used here:

| Field | Attributes | In the inspector |
|---|---|---|
| `target` | none | A node slot. Drag a node from the Hierarchy onto it. Typed: only `Node3D`s are accepted |
| `speed` | `Unit("m/s"), Range(0, 50)` | A number with "m/s" after it, clamped |
| `stop_distance` | `Unit("m"), Range(0, 10)` | Same, in meters |
| `face_target` | none | A checkbox |
| `distance` | `ReadOnly, Unit("m")` | Grayed out. Updates live while playing. Not saved |

@ref manual_reflection has the full list: `Group` and `Subgroup` for
collapsible sections, `Slider`, `Color` pickers, `Enum` dropdowns,
`NoSerialize`, `Hidden`, and the table of which C++ types are supported.
Stick to the plain names in that table (`f32`, `glm::vec3`, `std::string`);
the generator reads your header as text and doesn't resolve aliases.

\note A `Box<Node3D>` is saved as the target's uid, and node uids are only
unique within one scene file. A Follower can target any node in its own scene,
but not a node in another prefab or scene loaded beside it. For that, find the
target at run time with `find()` or through a service.

`toast::Box<T>` is how you hold on to another node. It's a counted handle: if
the target is destroyed, the box doesn't dangle, it just stops existing, so
check `target.exists()` before every use, not only once in `init`.

## Step 3: lifecycle functions

@snippet node_type/src/follow/follower.hpp lifecycle

These are found by name: the generator looks for member functions called
`init`, `tick`, `destroy` and so on, and records which ones each class has. They
aren't virtual, take no arguments, and can be private. Each level of the
inheritance chain runs its own, base first, so `Node3D::init` has already run
when `Follower::init` does, and you never call the base yourself.

| Function | When | Thread |
|---|---|---|
| `load()` | Fields were just read from the file, tree not linked yet | Loader |
| `init()` | The whole tree is built. Parents before children | Loader, or whoever spawned the node |
| `begin()` | The tree goes live (becomes the scene, or gets attached) | Main |
| `onEnable()` / `onDisable()` | The enabled flag changes, and around `begin`/`end` | Whoever changed it |
| `earlyTick()` / `tick()` / `lateTick()` | Every frame, while enabled | Wave workers, in parallel |
| `fixedTick()` | Every fixed step, while enabled | Wave workers |
| `lateFixedTick()` | Once per frame after the fixed steps | Wave workers |
| `end()` | The tree stops being live | Main |
| `destroy()` | The node is being destroyed; memory goes a frame later | Main |
| `editorTick()` | In the editor while nothing plays, on the active tab | Editor tick thread |

A node that declares none of the per-frame functions costs nothing per frame;
the scheduler leaves it out. @ref manual_nodes has the full lifecycle with a
diagram, and @ref manual_ticking explains the waves.

Note that `init` and `begin` also run in the editor, when a tab opens or you
add the node: the editor keeps a real node tree. The tick functions don't
(except `editorTick`).

## Step 4: init, destroy and the inspector warning

@snippet node_type/src/follow/follower.cpp init

Three things happen in `init`.

**The tick dependency.** Follower's `tick` reads `target->world_position`. Node
ticks run in parallel on worker threads, so if the target also moves in its
own tick, the two could run at the same moment on two threads and Follower would
read a half-written position. `addDependsOn(*target)` tells the scheduler that
Follower must tick after its target in every phase, so they never share a wave.
Call it in `init`, before the tree goes live; the edge reaches the schedule the
next time the scheduler recomputes, which a scene entering always triggers.

\htmlonly
<pre class="mermaid">
flowchart LR
  subgraph W1[Wave 1, in parallel]
    T[Target tick] 
    O1[other nodes]
  end
  subgraph W2[Wave 2, in parallel]
    F[Follower tick reads Target]
    O2[other nodes]
  end
  W1 --> W2
</pre>
\endhtmlonly

Without it, the code would usually work and occasionally jitter, the worst
kind of bug. The rule of thumb: in a tick, read and write your own node freely;
read another node only if you depend on it; write other nodes never (send an
event or fire a signal instead).

**The inspector message.** With no target, the node can't do anything. Rather
than failing quietly, `addInspectorMessage` puts a yellow warning at the top of
the node's inspector card. The `id` (any number you pick, unique within the
type) is the message's identity, so adding it again replaces it and
`removeInspectorMessage({.id = 1})` removes it. Use `NodeMessage::error` for a
red one when the node won't work at all.

@image html tutorial_follower_warning.svg "A Follower just added from the Add menu. init found no target, so the card opens with the yellow warning (1). Target (2) is the empty Box slot, Distance (3) is read-only, and Snap to target (4) is the Button method"

The message is set in `init`, so it reflects the state when the scene was
loaded. After you drag a target in, it stays until the tab is reopened or
the scene plays. For a check that follows every edit, run it from
`editorTick` too.

**The debug drawer.** `toast::debug::addDrawer(this, fn)` registers a function
that draws this node's debug shapes every frame while debug drawing is on. It
takes a plain function pointer, so the lambda can't capture: it gets the node
as `Node3D&` and casts it back. Remove it in `destroy`, before the node's memory
goes. (Drawers are also dropped when the extension unloads, so a hot reload is
safe.)

## Step 5: tick

@snippet node_type/src/follow/follower.cpp tick

Moving a `Node3D` is writing its transform. There are two sets of fields:

| Field | Space | Notes |
|---|---|---|
| `position`, `rotation`, `scale` | Local, relative to the transform parent | What's saved and shown in the inspector |
| `world_position`, `world_rotation` | World | Reading computes it from the parents; writing converts back to local |

Follower works in world space because the target may have a different parent.
Speeds are multiplied by `Time::delta()`, the scaled frame time in seconds:
it's zero while paused, follows `time.scale` for slow motion, and is clamped to
`time.max_delta` so a long hitch doesn't teleport anything. Use
`Time::rawDelta()` only for things that must ignore pause and slow motion.

The `m_arrived` flag with half a meter of slack is a small but typical detail.
Without the slack, a target sitting right at the stop distance would make the
follower cross the line back and forth and fire `arrived` every few frames.

## Step 6: facing the target

@snippet node_type/src/follow/follower.cpp face

Toast Engine is Z-up with +Y forward. A rotation that faces a direction is the basis
(right, forward, up) as a matrix, turned into a quaternion. Flattening the
direction first keeps the follower upright when the target is above or below
it. `Node3D::lookAt` would also work, but it takes a local-space position, and
we're in world space here.

## Step 7: a button

@snippet node_type/src/follow/follower.hpp methods

@snippet node_type/src/follow/follower.cpp snap

A reflected method with `Button("Snap to target")` becomes a button at the
bottom of the inspector card. It runs in the editor, without playing, which
makes buttons a good fit for setup helpers: snap to the ground, bake a path,
reset to defaults. Changes it makes to fields are saved with the scene like
any edit.

Reflected methods are also callable from Lua (`self:find("world/Guard"):snap()`
from another node's script) and by name from signals, which is the next step.
Methods with arguments are fine for Lua and signals; a button needs a method
with none.

## Step 8: the signal

@snippet node_type/src/follow/follower.hpp signal

A `signals::Signal<Args...>` member is reflected automatically, no attribute
needed. `arrived` carries one argument, the node it arrived at. `fire()` in
`tick` calls every connection right away, on the thread that fires: no queue,
no frame delay.

There are three ways to connect to it:

**In the editor.** Open the **Signals** panel with the Follower selected,
right-click `arrived` and pick **Add connection**, then pick the node to call
and the function name. Any reflected method or Lua function of that node works.
The connection is saved in the scene.

@image html tutorial_follower_signals.svg "The Signals panel with the Follower selected, in Coin Rush. arrived (1) has one connection, to the respawn function of the player script on Player (2), so the player goes back to the start whenever the follower catches it. The signals every node has are listed under Node (3)"

**From Lua.** In a script on any node:

```lua
local M = {}

function M:begin()
	local guard = self:find("world/Guard")
	guard.arrived:connect(self, "onGuardArrived")
end

function M:onGuardArrived(target)
	toast.info("the guard reached " .. target.name)
end

return M
```

**From C++.** On another node type:

```cpp
follower->arrived.connect(*this, [this](toast::Box<toast::Node> at) { open(); });
// or by name, which also reaches Lua functions on this node:
follower->arrived.connect(*this, "open");
```

Because `fire()` runs connections on the firing thread, a callback fired from
`tick` runs on a worker in the middle of the parallel tick. Keep callbacks to
touching their own node, and use `toast::defer()` for anything that needs the
main thread. @ref manual_signals explains the rules and when an event is the
better tool.

## Step 9: debug drawing

@snippet node_type/src/follow/follower.cpp draw

`toast::debug` draws lines, arrows, spheres, boxes and text for one frame.
The engine only defines the interface; a renderer extension draws it, and with no
renderer every call is a cheap no-op, so you never need to check. Drawers run
while debug drawing is on, which renderers usually tie to a toggle in the
viewport. For a one-off shape from anywhere (a hit point, a raycast), call
`toast::debug::line` and friends directly instead of registering a drawer.

## Step 10: build, add and try it

Build the extension and add it to a project (@ref tutorial_engine_extension, steps 5
and 6). Then in a scene:

1. In the Hierarchy, click **Add** and type `Follower`. It's listed with its
   blue path icon. Add it, and give it a mesh child so you can see it
   (a `MeshNode` with a capsule, if your renderer is mafia-voxels).
2. The inspector shows the yellow "No target" warning. Add any `Node3D` with a
   mesh as the target, a few meters away, and drag it onto **Target**.
3. Click **Snap to target**. The follower jumps to one meter from it, in edit
   mode.
4. Undo that (Ctrl+Z), give the target a script that moves it (the spinner from
   @ref tutorial_game_project, on a parent, works), and press F5.

The follower chases the target, the arrow turns green each time it arrives, and
**Distance** counts down in the inspector.

### The generated Lua stubs

The build also wrote a Lua stub for the type, which the editor copies into the
project's `.toast/lua/`:

```lua
---@class Follower : Node3D
---@field target any
---@field speed number
---@field stop_distance number
---@field face_target boolean
---@field distance number
---@field snap fun(self: Follower)
---@field arrived Signal1<Node>

---@type TypeMarker<Follower>
Follower = nil
```

The `Follower` marker is what scripts pass to typed lookups such as
`self:getChildren(Follower)`. (`target` comes out as `any` rather than
`Node3D`; node references aren't typed in stubs yet.)

## When it goes wrong

| Symptom | Cause | Fix |
|---|---|---|
| The type isn't in **Add** | The header isn't under `src/`, or the attribute is misspelled | The generator only scans `src/`; check the build log for its warnings |
| `void tick(f64 dt)` doesn't compile | Lifecycle functions take no arguments | Read `Time::delta()` |
| The follower jitters now and then | Reading a node you don't depend on | `addDependsOn` in `init` |
| A field shows the wrong widget | An alias type (`math::vec3`, a typedef) | Use the plain type names from @ref manual_reflection |
| Saved instances load as plain nodes after a rename | The saved type name changed | `NodeRegistry::registerAlias(old, new)` in the extension's `init` |
| Crash after deleting a node | A debug drawer outlived its node | `removeDrawer(this)` in `destroy` |

## Going further

- **mafia-physics** has a family of `Node3D` types: `Rigidbody` is the base,
  marked `Hidden, Interface` so it can't be added on its own, with
  `StaticRigidbody`, `DynamicRigidbody` and `KinematicRigidbody` deriving from
  it. Its `contact_begin`/`contact_end` signals have exactly the shape of
  `arrived` (`Signal<Box<Node>>`), and `Trigger` fires `on_enter`/`on_exit`.
  Its colliders draw their shapes with `debug::addDrawer`, as here.
  @ref tutorial_physics walks through it.
- **toast-input**'s `PlayerController` is mostly reflected methods
  (`setLayout`, `setLayer`, `playHaptic`, `setMouseLocked`) and `ReadOnly`
  fields that show the live state. Reflected methods double as Lua methods and
  signal targets, so one declaration serves C++, scripts and the Signals panel.
- **mafia-voxels** has the renderer's nodes. `DirectionalLight` and `FogVolume`
  use `Group(...)` to split long inspectors into sections, and `VoxelNode`
  registers a debug drawer the same way Follower does.
- **toast-curves** isn't a node extension, but its curve assets are what you'd
  put on a node as an `assets::Handle<curves::Curve>` field to drive speed or
  animation: an asset slot in the inspector, evaluated in `tick`.
- John Mafia's guards are Follower grown up: `NavAgent` paths around obstacles,
  `Enemy` adds perception and a state machine. @ref tutorial_lua_object builds a
  smaller one in Lua.

Next: @ref tutorial_lua_object, the same kind of behavior as a script.

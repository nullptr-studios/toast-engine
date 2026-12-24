@page scripting_lifecycle Script lifecycle

@tableofcontents

A script reacts to the engine by defining functions with particular names. They're the same lifecycle functions a
C++ node can declare, with one spelling change: `end` is a Lua keyword, so the script version is `_end`.

```lua
local M = {}

function M:init()    end   -- the tree is built; set up your own state, add dependencies
function M:begin()   end   -- the tree went live; look up other nodes
function M:tick()    end   -- every frame
function M:_end()    end   -- the tree left the live world

return M
```

Every callback is a method, called as `M.tick(self)` with no other arguments. There's no delta time parameter;
read `Time.delta()`, the scaled and clamped simulation delta in seconds, which is 0 while the game is paused.
Define only the callbacks you need. A script with no per-frame callback costs nothing per frame.

## Every callback

| Lua name | When it runs | Thread | Runs while disabled? |
|---|---|---|---|
| `load` | The node's own data was just deserialized from a prefab | Loader thread, or the caller | Yes |
| `init` | The tree is fully built, before it enters a live tree | Loader thread for async loads, else the caller | Yes |
| `begin` | The tree goes live: it becomes the scene root, moves to the global trees, is attached from the cache, or is spawned | Main | Yes |
| `onEnable` | Right after `begin`, and whenever the node becomes enabled | Main | (it's the switch) |
| `earlyTick` | Every frame, before transforms are updated | Worker pool, in waves | No |
| `tick` | Every frame, after transforms are updated | Worker pool, in waves | No |
| `fixedTick` | Once per fixed step, so zero, one or several times a frame | Worker pool, in waves | No |
| `lateFixedTick` | Once a frame, after all of the frame's fixed steps (not once per step, despite the name) | Worker pool, in waves | No |
| `lateTick` | Once a frame, after `lateFixedTick` | Worker pool, in waves | No |
| `onDisable` | Whenever the node becomes disabled, and right before `_end` | Main | (it's the switch) |
| `_end` | The tree leaves the live world: cached, or swapped out for another root | Main | Yes |
| `destroy` | Just before the node is freed | Main | Yes |
| `editorTick` | Every frame in the editor, on the active tab, while it's being edited rather than played | Editor tick thread | No |
| `save` | The node is about to be serialized | The caller | Yes |

### The same table, by mode and order

The table above says what each callback is for. This one says, for each one, whether it fires in each of the three
places a tree can live, and where it sits in the order. The number is the order within one node's life: a lower
number always runs before a higher one on the same node. Callbacks 5 to 9 repeat every frame in that order.

| # | Lua name | Edit tab | Play / Simulate in the editor | Player and shipped game | Thread |
|---|---|---|---|---|---|
| 1 | `load` | When the tab opens, a prefab is dropped in, pasted or rebuilt | When Play starts, while the copy is built | While the level loads | Whichever thread builds the tree; scripted nodes are built one job per interpreter |
| 2 | `init` | Right after `load` | Right after `load`, in the play workspace's constructor | Right after the tree is built | Same as `load` |
| 3 | `begin` | Right after `init` | On the first frame the Play tab is active, not before | When the tree goes live | Main (the engine tick thread) |
| 4 | `onEnable` | Right after `begin`, and when you tick a node's enabled box in the hierarchy | Right after `begin`, and on every re-enable | Same | Main |
| 5 | `earlyTick` | Never | Every frame while the Play tab is active and not paused | Every frame | Worker pool, in waves |
| 6 | `tick` | Never | Same | Every frame | Worker pool, in waves |
| 7 | `fixedTick` | Never | Every due fixed step, same conditions | Every due fixed step | Worker pool, in waves |
| 8 | `lateFixedTick` | Never | Once a frame, same conditions | Once a frame | Worker pool, in waves |
| 9 | `lateTick` | Never | Once a frame, same conditions | Once a frame | Worker pool, in waves |
| — | `editorTick` | Every frame, active tab only, and only while nothing is playing | Never | Never | Main (engine tick thread) |
| — | `save` | When the prefab is saved, autosaved or snapshot for Play | Never in practice | Only if game code saves a prefab | The caller |
| 10 | `onDisable` | When you untick enabled, and before `_end` on delete or close | On disable, and when Play stops | On disable, and before `_end` | Main |
| 11 | `_end` | When a node is deleted, rebuilt, or the tab closes | When Play stops | When the tree is cached or replaced | Main |
| 12 | `destroy` | Right after `_end` in the editor | Right after `_end` | When the node is freed | Main |

"Main" is the thread that runs the engine's frame. In a game that's the process's main thread. In the editor it
isn't the UI thread (Avalonia owns that one): the engine runs its frame on its own thread, which the editor code calls
the engine tick thread. Scripts never run on the UI thread.

A few rows are worth a second look. `begin` in a Play tab waits for that tab to be the one in front, so a game started
in a background tab doesn't start its music behind your back. `editorTick` stops in every edit tab while any Play or
Simulate tab exists, because edit tabs stop receiving events while the game runs. And `onEnable` in an edit tab isn't
only a load-time thing: ticking and unticking a node in the hierarchy really calls `onEnable` and `onDisable` on it
and its subtree.

If you know Unity, the mapping is close: `init` is `Awake`, `begin` is `Start`, `tick` is `Update`, `fixedTick` is
`FixedUpdate`, `lateTick` is `LateUpdate`, and `onEnable`/`onDisable` are the same. In Godot terms, `begin` is
`_ready` and `tick` is `_process`. The difference that matters is `_end`: a Toast Engine node can leave the live world and
come back (parked in the cache, then attached again), so `begin` and `_end` can run several times in a node's life,
while `init` and `destroy` run once.

@htmlonly<pre class="mermaid">
stateDiagram-v2
  direction LR
  [*] --> Loaded: load
  Loaded --> Built: init
  Built --> Live: begin, onEnable
  Live --> Live: earlyTick, tick, fixedTick,<br/>lateFixedTick, lateTick
  Live --> Disabled: onDisable
  Disabled --> Live: onEnable
  Live --> Parked: onDisable, _end
  Disabled --> Parked: _end
  Parked --> Live: begin, onEnable
  Parked --> [*]: destroy
</pre>@endhtmlonly

@ref manual_nodes has the C++ view of these stages, and @ref manual_world explains the trees (root, global, cache)
a node moves between.

### What to put where

| Callback | Good for | Not for |
|---|---|---|
| `init` | Resetting your own fields; `addDependsOn` and `interactsWith`; subscribing to events; connecting your own signals | Finding nodes outside your own prefab: the rest of the level may not be attached yet |
| `begin` | Looking up other nodes and keeping the handles; connecting to other nodes' signals | Expensive work, since it runs again every time the node comes back from the cache |
| `tick` | Gameplay | Changing the tree directly (use `defer`) |
| `fixedTick` | Things that must step at a fixed rate in lockstep with physics | Things that only matter once a frame: it can run several times in one frame, or not at all |
| `_end` | Undoing what `begin` did to other nodes | Unsubscribing events: that happens on its own |
| `destroy` | Telling other nodes you're gone | Anything that needs the rest of the tree intact afterwards |

## The order things happen in a frame

Every frame the engine runs the same steps. Your callbacks are the highlighted ones:

@htmlonly<pre class="mermaid">
flowchart LR
  subgraph one["Before the fixed steps"]
    direction TB
    A["Poll window and events<br/>event handlers run, defer() functions run"] --> B["Deliver queued script calls<br/>(ScriptDispatch)"]
    B --> C["Extensions: earlyTick"]
    C --> D["World: free destroyed nodes,<br/>attach loaded trees, spawn"]
    D --> E["earlyTick waves"]:::script
    E --> F["Update transforms"]
    F --> G["tick waves"]:::script
  end
  subgraph two["Fixed steps and after"]
    direction TB
    H{{"Fixed step due?"}}
    H -- "yes (repeat)" --> I["fixedTick waves"]:::script
    I --> H
    H -- no --> J["lateFixedTick waves"]:::script
    J --> K["lateTick waves"]:::script
    K --> L["Extensions and layers tick<br/>(the renderer draws here)"]
    L --> M["Assets: hot reloads detected"]
  end
  one --> two
  classDef script fill:#f3e6f7,stroke:#9b4fb3,color:#222
</pre>@endhtmlonly

After every wave, calls that had to wait for a busy interpreter are delivered (@ref scripting_nodes_calls). `defer`
functions don't run in the frame that queued them: they run on the main thread when the next frame polls its events,
before any node ticks. Events you send arrive at the same point.

## Which callbacks fire in the editor

Opening a level in the editor builds the tree the same way the game does, so `load`, `init`, `begin` and `onEnable`
run on your scripts while you're only editing. The per-frame ticks don't. An edit-mode workspace calls `editorTick`
on the active tab and nothing else. Press Play and the play copy goes through the whole lifecycle again, then ticks
normally.

| | Edit mode | Playing |
|---|---|---|
| `load`, `init`, `begin`, `onEnable` | When the level opens, and when a node or prefab is added, pasted or rebuilt | When Play starts |
| `earlyTick` ... `lateTick` | Never | Every frame |
| `editorTick` | Every frame, active tab only | Never |
| `onDisable`, `_end`, `destroy` | When a node is deleted or rebuilt, or the level closes | When the play copy is torn down |
| Hot reload | Yes | No |

So keep `init` and `begin` free of side effects you don't want while editing. Lookups and setting up your own fields
are fine. For anything else (starting music, locking the mouse, spawning the first wave, sending a "level started"
event) ask the node first:

```lua
function M:begin()
    self._door = self:find("Door")          -- fine in any mode
    if self:playMode() == PlayMode.editor then return end
    self:spawnWave(1)                       -- only when the game is really running
end
```

`self:playMode()` returns `PlayMode.editor` in an edit tab, `PlayMode.play` for Play (and in the player and a
shipped game) and `PlayMode.simulate` for Simulate. It's fixed for the node's life: the play copy is a separate tree
that says `play` from its own `load` onwards. @ref scripting_globals_playmode has the details.

`editorTick` is where a script does editor-only work, like drawing its trigger radius with `Debug` so a designer can
see it while placing the node.

```lua
function M:editorTick()
    Debug.drawSphere(self.world_position, self.radius, vec4(0, 1, 0.5, 1))
end
```

@image html scripting_editor_tick_gizmo.svg "Not playing, and the sentries from the Lua game object tutorial still draw their view cones, because their scripts call Debug.drawCone from editorTick. The selected sentry (1) and its cone (2)"

### One Play session, start to finish

Here's what your script sees, in order, when you open a level, press Play, play for a while and stop. There are two
trees the whole time: the one you're editing and the play copy.

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant Ed as Edit tab tree
  participant Pl as Play copy
  Note over Ed: open the level
  Ed->>Ed: load, init, begin, onEnable
  loop every frame while editing
    Ed->>Ed: editorTick (active tab only)
  end
  Note over Ed,Pl: press Play
  Ed->>Ed: save (the tree is serialized into a snapshot)
  Pl->>Pl: load, init (built from the snapshot)
  Note over Ed: editorTick stops: edit tabs<br/>take no events while a game runs
  Note over Pl: first frame the Play tab is in front
  Pl->>Pl: begin, onEnable
  loop every frame, Play tab active and not paused
    Pl->>Pl: earlyTick, (extension play hooks), tick
    Pl->>Pl: fixedTick x N, lateFixedTick, lateTick
  end
  Note over Pl: pause or switch tabs: nothing ticks,<br/>the frame stays frozen for inspection
  Note over Ed,Pl: press Stop
  Pl->>Pl: onDisable, _end, destroy
  Note over Ed: editorTick resumes
</pre>@endhtmlonly

The edit tree never sees `tick`, and it doesn't get `_end` when Play starts: it simply keeps existing, untouched,
while the copy runs. Anything a script changes during Play changes the copy. When you stop, the copy is thrown away
and the level is exactly as you left it.

Two details catch people. Switching to another tab while playing freezes the game, the same as pausing, because a
play tab only ticks while it's the active one. And editor extensions can register play hooks
(`IWorkspaceHost::registerPlayHook`, the voxel extension uses one to rebuild queued volumes) that run between
`earlyTick` and the transform update, so whatever a hook moves is already in place when `tick` runs.

@ref editor_manual_play covers Play mode from the editor's side.

## Only what's there at load ticks

The engine decides which callbacks a script has once, right after it runs the chunk, by looking at the function fields
of the returned table. A node with no per-frame callback (in C++ or in any of its scripts) isn't in the tick schedule
at all.

The flip side is that adding a function later does nothing:

```lua
function M:init()
    self.tick = function(self) end   -- never called: the tick mask was taken at load
end
```

Define every callback at the top level of the file. If a script only sometimes needs to tick, define `tick` and return
early from it. Callbacks are also looked up directly on your table (a raw lookup), so a function provided through a
metatable or some other indirection isn't found.

## Several scripts, and C++

When a node has C++ lifecycle functions and scripts, the C++ ones run first, base class to derived, and then each
script in the order of the node's `scripts` list:

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant E as Engine
  participant N as Node3D::tick (C++ base)
  participant G as Grunt::tick (C++ derived)
  participant S0 as script #0 tick
  participant S1 as script #1 tick
  E->>N: tick
  E->>G: tick
  E->>S0: tick(self)
  E->>S1: tick(self)
</pre>@endhtmlonly

Every script that defines `tick` gets it. One script doesn't hide another's, and there's no way to stop the rest from
running.

A disabled node skips `earlyTick`, `tick`, `fixedTick`, `lateFixedTick`, `lateTick` and `editorTick`, scripts
included. The other callbacks still run, so a disabled node still gets `init` and `destroy`. Disabling is
`self:enabled(false)`, and a disabled parent switches off its whole subtree.

\note `node:enabled(true)` on a node whose parent is disabled does nothing at all, not even remember the value. When
the parent comes back, the child comes back enabled anyway.

## Ticks run on worker threads

The per-frame ticks (`earlyTick`, `tick`, `fixedTick`, `lateFixedTick`, `lateTick`) run in parallel. The scheduler sorts the live
tree into waves, where a node's wave comes after every node it depends on, and runs each wave across the thread pool.
Nodes in the same wave can run at the same moment on different threads, unless they share an interpreter, in which
case they run one after another on one thread.

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  subgraph cluster_w0 { label="Wave 0"; fontname=Helvetica; style=rounded; Player; Turret; Door; }
  subgraph cluster_w1 { label="Wave 1"; fontname=Helvetica; style=rounded; Camera; TurretAim; }
  subgraph cluster_w2 { label="Wave 2"; fontname=Helvetica; style=rounded; HUD; }
  Player -> Camera [label="Camera depends on Player"];
  Turret -> TurretAim;
  Camera -> HUD;
}
@enddot

That comes down to a short list of rules:

- Read and write your own node however you like.
- Read another node freely if you depend on it (it finished its tick in an earlier wave).
- Writing to a node you don't own while it might be ticking is a race. Send it an event, fire a signal, or call a
  function on it and let it change itself.
- Don't change the shape of the tree from a tick. Creating children takes a write lock on the tree, which isn't safe
  from a parallel tick. Wrap it in `defer`.

```lua
function M:tick()
    if self._wants_spark then
        self._wants_spark = false
        defer(function()
            local spark = self:create(Node3D)
            if spark then spark.position = vec3(0, 0, 2) end
        end)
    end
end
```

`defer` only takes a function written in a script. Anything else raises `defer expects a function as its argument`,
and a C function raises `defer: the function does not belong to a script interpreter`. The function keeps its
upvalues, `self` included, and runs on the main thread at the start of the next frame. By then the node might be
gone: if the script was reloaded or its node destroyed in between, using `self` raises the "script instance was
unloaded" error. Check `exists()` on any handles deferred work uses.

### Ordering two nodes

If your script reads something another node writes in its own tick, make yours run after it. Call `addDependsOn`
from `init`, because the schedule only picks up a new edge when the tree changes:

```lua
function M:init()
    local turret = self:find("Turret")
    if turret then self:addDependsOn(turret) end
end
```

`self:interactsWith(other)` is the other knob. It doesn't order anything. It tells the scheduler both nodes call into
each other's Lua, so they run on the same job and their calls go through at once instead of being queued.

| | `addDependsOn(other)` | `interactsWith(other)` |
|---|---|---|
| Guarantees | `other` finished its tick before yours starts | Both run on the same job, never at the same moment |
| Use when | You read what `other` wrote this frame | You call `other`'s script functions and need them to run now |
| Takes effect | Next time the schedule is rebuilt (call it from `init`) | Next frame |
| Cost | Fewer nodes per wave | Less parallelism between the two |

\warning A dependency on a node that doesn't tick at all is dropped when the schedule is built, and it takes its
transitive edges with it: if A depends on B and B (which never ticks) depends on C, A and C end up unordered. Depend
on C directly.

\hood
Lifecycle calls (`init`, `begin` and friends) are serial unless the tree has at least
`scripting.parallel.min_lifecycle_scripts` scripted nodes (default 16, range 1 to 4096) and the pool has at least two
interpreters. Then they go level by level: C++ natives serially, scripts in parallel. Setting
`TOAST_SERIAL_LIFECYCLE` in the environment forces serial lifecycles, which helps when you're bisecting an ordering
bug.

Wave workers run inside `LuaState::NonBlockingScope`, so a worker that finds an interpreter busy picks up other work
instead of sleeping on its lock. Calls that couldn't get their interpreter are queued in `ScriptDispatch` and
delivered after the wave, in order per interpreter, and in parallel when at least `scripting.parallel.min_batch`
(default 8, range 1 to 1024) are waiting. @ref manual_ticking and @ref arch_threading go through the wave executor
in depth.

The bookkeeping for hot reload lives in `Node::m_lifecycle`: flags for loaded, initialized, begun and enabled, set
and cleared as each callback runs, which is how `Node::reloadScripts()` knows which callbacks to replay.
\endhood

Next: @ref scripting_nodes

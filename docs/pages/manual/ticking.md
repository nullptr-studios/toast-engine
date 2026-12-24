@page manual_ticking Ticking, the wave executor and tree locks

@tableofcontents

Toast Engine ticks nodes in parallel. It does it without asking you to split your game into systems, and without locks around
node fields. The trick is a schedule: the engine knows which nodes read which other nodes, because you told it, and
it runs everything else at the same time. This page explains how that schedule is built, how a frame runs it, and
what you may and may not touch from inside a tick. @ref arch_threading goes further into the executor's internals.

## Where node ticks sit in a frame

The engine ticks every node owner (the World, plus the editor's workspaces) at fixed points in `Engine::tick()`:

1. Time advances. Settings changes queued since last frame are applied.
2. Window and engine events are dispatched, including the world events that load, cache and destroy trees.
3. Extensions' `earlyTick()`.
4. Owners' `tick()`. For the World that's: free last frame's destroyed nodes, adopt finished loads and spawns, run the
   `early_tick` phase, sync every Node3D's transform (parents first), run the `tick` phase.
5. Zero or more fixed steps. Each runs owners' `fixedTick()` (the `fixed_tick` phase), then extensions', then
   application layers'.
6. Owners' `lateTick()`: the `late_fixed_tick` phase, then the `late_tick` phase. Once each.
7. Extensions' and layers' `tick()`, then asset housekeeping.

A few consequences. `earlyTick()` is the place to move things that `tick()` should see moved, because the transform
sync sits between them. Physics extensions step in their extension `fixedTick()`, after the nodes' `fixedTick()`, so
forces your nodes apply in a step are seen by that step. And `lateFixedTick()` runs once per frame after all the steps,
whatever its name suggests; it's where you read the result of this frame's simulation.

| Phase | Runs | Parallel |
|---|---|---|
| `early_tick` | once a frame | yes, in waves |
| `tick` | once a frame | yes, in waves |
| `fixed_tick` | once per fixed step (`time.fixed.rate`, default 60 Hz) | yes, in waves; serial when `time.fixed.parallel` is off |
| `late_fixed_tick` | once a frame | yes, in waves |
| `late_tick` | once a frame | yes, in waves |

Each fixed step runs all of its waves before the extensions step, so a physics extension never overlaps a node's
`fixedTick()`. If your nodes call something from `fixedTick()` that isn't thread-safe, turn `time.fixed.parallel` off
(**Parallel fixed tick**, an advanced Time setting). The phase then runs on the main thread, one node at a time, in wave
order. The fixed-step accumulator and its limits are on @ref manual_time.

## From dependencies to waves

The schedule is built from the dependency graph: every `addDependsOn()` edge, every parent edge from `parent()`, and
every Node3D's edge to its transform parent. An edge from A to B means B ticks after A.

\htmlonly<pre class="mermaid">
flowchart LR
  G[Registered edges] --> C[Split into connected groups]
  C --> F[Drop nodes that don't tick<br/>or aren't live, bridge their edges]
  F --> T[Find cycles, Tarjan]
  T --> L[Level = 1 + deepest predecessor]
  L --> P[Copy per phase, drop empty waves]
</pre>\endhtmlonly

`TickScheduler::compute()` does it in five steps.

1. It splits the nodes into groups connected by any chain of edges. Groups never constrain each other.
2. It drops nodes that have no per-frame function or aren't in the scene or a global tree. Their edges survive: if C
   waits for B and B waits for A, C still waits for A when B is dropped, because the edges are bridged through
   dropped nodes.
3. It runs Tarjan's algorithm on each group. A cycle of dependencies (A waits for B, B waits for A) has no valid order,
   so its nodes become one cluster that ticks serially on one thread. The order inside a cluster is stable between
   recomputes but otherwise arbitrary, so don't build cycles on purpose.
4. It gives every item a level: one more than the highest level among its predecessors, with sources at 0. Every item
   with level N, from any group, goes in wave N.
5. It copies the waves into each phase, keeping only items that define that phase's function, and drops waves that end
   up empty. A node with only `tick()` doesn't appear in `late_tick`, and a phase has no idle barriers.

A small scene makes it concrete. Say the player, an enemy and a turret all tick, the camera rig depends on the player,
and the camera is a Node3D under the rig:

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10];
  subgraph cluster_w0 { label="wave 0"; color=lightgrey; Player; Enemy; Turret; }
  subgraph cluster_w1 { label="wave 1"; color=lightgrey; Rig; }
  subgraph cluster_w2 { label="wave 2"; color=lightgrey; Camera; }
  Player -> Rig -> Camera;
}
@enddot

Three waves. The first runs three nodes in parallel, the others one each. Depth matters more than width: a chain of N
nested Node3Ds that all tick is N waves deep, and each wave boundary is a point where every thread waits for the
slowest item. Flat hierarchies of ticking nodes schedule better than deep ones.

The schedule is rebuilt on structural changes, not per frame: a scene swap, a cache, an attach, a destroy, a script
hot reload, a runtime `create()` or `spawn()`, and a dependency edge that's new. Most of those can happen on a worker
mid-phase, when rebuilding would pull the waves out from under running nodes, so they only set a flag. The owner checks
it at the top of its `tick()`, before the first phase, and rebuilds there. The cost is one frame: something spawned or
wired up during frame N ticks in its new place from frame N+1.

Dependencies still belong in `init()` where you can. It runs before the tree goes live, so the first schedule already
has the edge and there's no frame where the node ticks in the wrong wave.

\hood
Cost is linear in nodes plus edges, with hash map overhead per node. `m_wave` on each node records its wave index per
phase (255 means not scheduled) for debugging tools; it's a `u8`, so a phase deeper than 255 waves wraps the recorded
number but still runs correctly. Tarjan is recursive, with recursion depth equal to the longest dependency chain,
which is fine for scene graphs and would overflow the stack on a chain of tens of thousands of nodes.

`World::graphviz()` returns the whole schedule as a Graphviz graph, one cluster per phase and wave, gold sub-clusters
for cycles. Nothing in the engine or editor calls it yet; it's there for a debugger's watch window.
\endhood

## How a wave runs

A wave is a list of items, nodes or clusters, that don't depend on each other. Before running it, the scheduler splits
it into jobs, and that split is all about Lua.

Lua interpreters are single-threaded. Toast Engine keeps a pool of `1 + workers` of them, and every node with scripts is
placed on one. If two scripted nodes on the same interpreter ran on two threads at once, the interpreter would be
corrupted. So `planWave()` maps each item to the interpreters it needs (its own scripts for this phase, plus the
interpreter named by `luaAffinity()` for C++ nodes that call script callbacks, plus every `interactsWith()` partner's
interpreter) and merges items that share an interpreter, directly or through a chain, into one job. A job's items run
one after another. Items that need no Lua at all are one job each.

The plan is cached per wave and only redone when scripts move between interpreters in a way that breaks it.

Then `runJobs()`, the wave executor, runs the jobs:

- It queues one helper on the thread pool per worker (never more than there are jobs), capped globally at
  `world.scheduler.queued_helpers` per worker so overlapping waves can't flood the pool.
- Each helper loops. It takes one item from a scripted job nobody else is in, round-robin. If there isn't one, it
  grabs a batch of plain jobs with a single atomic add; the batch is sized for about eight grabs per worker, between 1
  and 32 jobs. If there's nothing to take, it spins briefly, yielding every eighth miss, until the wave is done.
- The calling thread spins until a helper has started, up to a grace period, and then only waits. If no helper starts
  in time, it runs the loop itself. On a pool worker it skips the wait and just works.
- It returns when every item is done and every helper has left the loop.

Scripted jobs run one item at a time with a try-lock, so a long scripted job doesn't pin a thread while others have
work. Plain jobs come in batches because they're cheap to hand out and there are usually many.

After each wave, calls between scripts that couldn't run during the wave (their target interpreter was busy) are
delivered. Then the next wave starts.

### Tuning

These live in the `world` settings group and are marked advanced. The defaults suit most machines.

| Key | Default | Range | What it changes |
|---|---|---|---|
| `world.scheduler.queued_helpers` | 4 | 1 to 64 | Helper jobs allowed in the pool queue per worker, across all running waves |
| `world.scheduler.grace_idle` | 2000 µs | 0 to 20000 | How long the caller waits for a helper to start when some workers are idle |
| `world.scheduler.grace_busy` | 150 µs | 0 to 20000 | The same, when every worker is busy |

The grace values are a bet. Waiting lets a helper take the wave while the main thread stays free to wait cheaply;
not waiting avoids stalling when the pool is busy with asset loads. If a profile shows the main thread spinning in
"Wait for workers" with idle workers, lower `grace_idle`.

## Lifecycle stages in parallel

`init()`, `begin()` and `onEnable()` run over a whole tree at once when it loads or goes live, parents before
children. Usually that's a plain depth-first walk on one thread. When a tree has at least
`scripting.parallel.min_lifecycle_scripts` scripted nodes for the stage (default 16) spread over at least two
interpreters, it goes level by level instead: the C++ functions of one depth level run serially on the calling thread,
then that level's scripts run in parallel, one job per interpreter. Parents still finish both before any child starts.

Set the environment variable `TOAST_SERIAL_LIFECYCLE=1` to force the serial path while you debug a load-order problem.

## What you can touch from a tick

Your tick runs on some pool worker, at the same time as every other item in your wave. The rules follow from that.

You can always read and write your own node's fields. Nobody else in your wave touches them, unless you share them on
purpose.

You can read nodes you depend on. They finished in an earlier wave and won't run again this phase.

You can read your parent, through `parent()`, which registers the dependency for you.

You can call `find()`, `search()`, `childrenSnapshot()` and the type queries. They take the owner's tree read lock.

You can call `create()` and `spawn()` on a live node. They take the write lock just around the link change, and run
the new node's lifecycle on your thread.

You must not write fields of a node in your wave that you don't own. That's a data race, and since the wave contents
change when the tree does, it'll show up on some machines and not others. If you need to push data into another node,
make it depend on you and let it read, or send an event, or connect a signal.

You must not hold a `Node&` or `Node*` past the end of the tick. Hold a Box.

Don't call `toast::ThreadPool::waitIdle()` from a tick. You're on a pool worker, and waiting for the pool from inside
it deadlocks.

### Calling into other nodes' scripts

From a scripted tick, calling `other:someFunction()` on a node whose scripts live on a different, busy interpreter
doesn't block. The call is queued and runs at the end of the wave, and the log says so once per caller and target (for the first 32 pairs):

```
Player (aB3dE5fG7hJ) called Door (Kx9mN2pQ4rS) while its interpreter was busy, so it waits for the end of the wave. If it has to run at once, declare it with interactsWith()
```

`self:interactsWith(door)` in `init()` makes the planner put both nodes' interpreters in one job, and the call then runs
immediately. It doesn't order them; add `addDependsOn()` too if you need that. @ref scripting_events has the rest of the
Lua side.

## Tree locks

Each owner has one shared mutex that guards the tree's structure: who is whose parent and child. It doesn't guard node
fields; the schedule does that. Readers (`find`, `search`, `parent`, `childrenSnapshot`) take it shared. Writers
(`create`, `spawn`, attach, cache, destroy) take it exclusive, briefly, around the link changes only. Lifecycle
callbacks always run outside it, because they call `find()`.

You'll rarely take one yourself. If you iterate `children()` from a worker while another thread might spawn under the
same node, use `childrenSnapshot()`, or hold a `toast::TreeReadLock`:

```cpp
{
	const toast::TreeReadLock lock(*this);
	for (const toast::Box<toast::Node>& child : children()) {
		// safe while the lock is held, but don't call find() in here
	}
}
```

A thread may hold one tree lock at a time, of any owner. Taking a second asserts with
`A thread asked for the lock of a node tree while it holds one`. That rule is what keeps the lock deadlock-free with
several owners, and it means no query, `create()` or `parent()` call inside a block like the one above.

## Profiling the schedule

Tracy shows each phase as a zone, each wave inside it as `Wave #N: <items> items in <jobs> jobs`, and each helper's
loop as `Wave worker`. A wave with many items and one job means scripted nodes piled onto one interpreter. A long gap
between waves means a chain of dependencies too deep for the work in it.

Per-node tick zones are off by default, because thousands of zones a frame swamp the profiler. Build with
`TOAST_PROFILE_NODE_TICKS` defined to get one per node per phase. Lifecycle calls always get one. `TOAST_TICK_PROFILE=1`
in the environment logs the average time of each engine phase every two seconds, without Tracy. @ref manual_logging
covers Tracy in general.

Next: @ref manual_reflection

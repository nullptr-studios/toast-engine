@page arch_threading Threads, the wave executor and tree locks

@tableofcontents

Toast Engine ticks nodes on every core without asking you to lock anything. That works because the engine knows, before a
phase starts, which nodes may touch which: you told it with `addDependsOn()` and `interactsWith()`. From that it builds
*waves*, groups of nodes that can't affect each other, and runs one wave at a time across the thread pool. Inside a
wave nothing needs a lock. Between waves, everything a node depends on has already finished.

This page follows that idea down to the code: which threads exist, how a schedule is computed, how a wave is cut into
jobs, how the executor runs them, where Lua's single-threaded interpreters fit, and what the tree locks do and don't
protect. If you only want the rules for gameplay code, @ref manual_ticking and @ref manual_threading are shorter.

## The threads

| Thread | Created by | Runs |
|---|---|---|
| Main (tick) thread | The host | `toast_tick()`: everything in `Engine::tick()`, fixed steps, extension hooks, event dispatch |
| `ThreadPool::worker-N` | `toast::ThreadPool`, one per hardware thread | Wave jobs, parallel lifecycles, loader jobs, the logger's drain, your `ThreadPool::push` jobs |
| World loads | `std::async` in `World::loadNode()` | Reading a prefab, instantiating it, running `init` |
| Editor UI thread | Avalonia | Everything in the C# app; calls the engine only through the tick queue |
| Editor compositor threads | Avalonia | `toast_viewport_*` frame transport, straight into the renderer |

"Main thread" means whichever thread calls `toast_tick()`. In the player that's the process's first thread. In the
editor it's a background thread the app starts (`ToastEngine.TickLoop`), and the UI thread is a different thread
entirely. Anything marked \mainthread in the API reference means the tick thread.

The pool has two queues. Normal jobs always go first. Low-priority jobs (`lpPush`) run on at most
`max(workers / 2, 1)` workers at a time, so a pile of background work can't starve a wave. With no pool instance a job
runs inline on the caller, which the logger relies on during early startup and late shutdown.

Don't call `ThreadPool::waitIdle()` from a worker. The worker would wait for jobs queued behind itself.
`ThreadPool::onWorkerThread()` tells you where you are.

## Which phases run in parallel

| Phase | How it runs |
|---|---|
| `early_tick`, `tick`, `late_fixed_tick`, `late_tick` | In waves, across the pool |
| `fixed_tick` | In waves, once per accumulator step. Serially on the main thread when `time.fixed.parallel` is off |
| `init`, `begin`, `end` and the other lifecycle calls | Serially, unless a tree has enough scripts to make parallel worth it (below) |
| Extension hooks, layers, event callbacks | Main thread |

`World::fixedTick()` calls `TickScheduler::runFixedTick()`, which picks `runPhase()` or `runPhaseSerial()` from that
setting on every step, so you can flip it while a game runs. Turning it off is also a quick way to find out whether a
bug is a race between two `fixedTick()` functions. `late_fixed_tick` runs once per frame like `late_tick`, not once per fixed step, despite the name.

## Building the schedule

Each node owner has a `TickScheduler` (`world/tick_scheduler.cpp`). `addDependsOn(other)` stores an edge "other ticks
before me" and `interactsWith(other)` records a pair that must share a Lua job. Neither changes the schedule on its
own. The schedule is recomputed by `World::computeDependencyGraph()` only when the tree changes shape: a root swap,
moving a tree to or from the cache or the globals, attaching a node, draining the destroy queue, a script hot
reload. That's why dependencies belong in `init()`, before the tree goes live.

`TickScheduler::compute()` does this:

1. Make sure every node has (possibly empty) adjacency lists.
2. Split the graph into connected components (`subgraphSeparation`, a BFS in both directions).
3. Drop nodes that can't tick: no per-frame hook at all, or not in the root or a global tree.
4. Bridge the dropped nodes (`bridgeDroppedNodes`). If C waits for B and B waits for A, C still waits for A when B
   has no tick function, so every path through a dropped node becomes a direct edge.
5. Run Tarjan's algorithm per component. A strongly connected component, a dependency cycle, becomes one
   `NodeCluster` whose nodes run serially, in one job.
6. Assign waves by longest path: an item's wave is one more than the deepest wave it depends on.
7. Copy the waves per phase (`optimizeWaves`), dropping items without that phase's hook and empty waves, and record
   each node's wave index in `Node::m_wave`.

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  subgraph cluster_w0 { label="wave 0"; fontname=Helvetica; fontsize=10; style=rounded; Input; Wind; }
  subgraph cluster_w1 { label="wave 1"; fontname=Helvetica; fontsize=10; style=rounded; Player; Trees; }
  subgraph cluster_w2 { label="wave 2"; fontname=Helvetica; fontsize=10; style=rounded; Camera; }
  Input -> Player [label="Player.addDependsOn(Input)"];
  Wind -> Trees;
  Player -> Camera;
  Score [label="Score\n(no tick: dropped)", style=dashed];
}
@enddot

Cycles don't fail. They just lose the parallelism inside the cycle. The recursion in Tarjan's algorithm does mean a
very long dependency chain costs stack depth, and `m_wave` is a `u8`, so past 255 waves the recorded index wraps
(the schedule itself is fine).

## Cutting a wave into jobs

A wave is a list of items, each a node or a cluster. Most could run on any thread, except for Lua. A Lua interpreter
is single-threaded, and the engine keeps a pool of them (`1 + workers`), each script runtime living on exactly one. Two
nodes whose scripts share an interpreter can't tick at the same time, and neither can a node and the partner it
`interactsWith()`.

`planWave()` handles that with a union-find over interpreter indices. Every item lists the interpreters it needs (its
own, plus each interaction partner's), and every interpreter an item needs is merged into one set. Then:

- each set becomes one *scripted* job whose items run serially, in order;
- each item that needs no interpreter becomes its own *plain* job;
- scripted jobs are sorted longest first and placed before all plain jobs.

Plans are cached per wave, keyed by the wave's address and `ScriptRuntime::placementGeneration()`. When the
generation moves (scripts loaded, interpreters reassigned, a new interaction), `planFor()` first checks whether the
old plan still covers every item with the interpreters it needs, and replans only if it doesn't. Keeping a plan that
still fits also keeps the same thread ticking the same nodes, which is kinder to caches.

## The executor

`_detail::runJobs()` (`world/wave_executor.cpp`) runs one wave's jobs and returns when they're all done.

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant M as Main thread
  participant P as Pool queue
  participant W as Workers
  M->>P: push up to min(jobs, workers) helpers
  M->>M: spin until a helper enters,<br/>or the grace period ends
  P->>W: helper starts the work loop
  loop until remaining == 0
    W->>W: claim one item of a free scripted job
    W->>W: else grab a batch of plain jobs
    W->>W: else spin, yield every 8th miss
  end
  W-->>M: remaining.notify_all()
  M->>M: wait remaining == 0, then inside == 0
</pre>\endhtmlonly

The work loop is the same for every thread that joins. It first tries the scripted jobs, round-robin from a starting
point that differs per thread. Each scripted job has a `Claim`, on its own cache line, with a next-item index and a
try-lock flag. A thread that wins the flag runs exactly one item and lets go, so the longest job doesn't pin one
thread while others sit idle. When no scripted item is free it takes a batch of plain jobs with one `fetch_add`. The
batch is `clamp(plain_jobs / (workers * 8), 1, 32)`, about eight grabs per worker. When there's nothing to take, it
spins 32 `pause` instructions and yields on every eighth miss.

Helpers are queued as raw pool jobs, at most one per worker and never more than there are jobs. A global counter caps
queued-but-not-started helpers at `workers * world.scheduler.queued_helpers` (default 4), so overlapping waves from
several owners can't flood the queue with helpers that will find nothing to do.

The caller's behavior depends on where it is. On a pool worker it can't wait for other pool jobs (they might be
queued behind it), so it just runs the loop. Otherwise it spins until a helper has entered the loop or a grace period
passes: `world.scheduler.grace_idle` (2000 µs) when some workers are idle, `world.scheduler.grace_busy` (150 µs) when
none are. If no helper made it in time, the caller works the wave itself. Either way it then waits for the remaining
count to reach zero.

\hood
The shared `Run` state is held by `shared_ptr` because a helper can start after the wave has finished; it sees
`remaining == 0` and leaves without touching anything else. The caller also waits for `inside` (threads currently in
the loop) to reach zero before returning, because `jobs` and the item callback live on its stack and a helper may be
between its last item and its exit. `ItemRunner` is a two-pointer `function_ref`, which is safe only because of that
second wait.
\endhood

## Lua inside a wave

Wave workers run inside a `LuaState::NonBlockingScope`. A thread in that scope never waits for an interpreter: if a
script calls a node whose interpreter is busy on another thread, the call goes into `ScriptDispatch`'s queue instead.
The first time a given caller and target meet like that, the log says so once:

```
X (uid) called Y (uid) while its interpreter was busy, so it waits for the end of the wave. If it has to run at once, declare it with interactsWith()
```

`ScriptDispatch::deliver()` runs those calls after every wave (`TickScheduler::runPhase`), after the owners' tick, and
right after `event::pollEvents()` each frame. It only runs from a thread that owns no interpreter, and it delivers in
parallel when a batch has at least `scripting.parallel.min_batch` (8) calls and there's more than one worker, one job
per interpreter so per-interpreter order is kept.

Lifecycles get the same treatment more cautiously. `TickScheduler::runLifecycle()` stays serial unless all of these
hold: a `LuaState` exists, there are workers, the caller isn't a worker and owns no interpreter,
`TOAST_SERIAL_LIFECYCLE` isn't set to anything other than `0`, the tree has at least
`scripting.parallel.min_lifecycle_scripts` (16) nodes whose scripts have that hook, and they span at least two
interpreters. In parallel mode it goes level by level: native C++ hooks serially,
scripts in parallel.

## What's safe inside tick()

| Doing this from a node's `tick()` | Safe? |
|---|---|
| Read and write your own fields | Yes |
| Read fields of a node you `addDependsOn()` | Yes, it finished in an earlier wave |
| Write fields of another node in the same wave | No. Make it a dependency, or send an event |
| `find()`, `search()`, `childrenOfType()` | Yes, they take the tree's read lock |
| `create()`, `spawn()` | Yes, in the root or a global tree; they take the write lock briefly |
| Call `World` directly | No. Send `LoadNode`, `DestroyNode` and friends |
| Keep a `Node&` or `Node*` for next frame | No. Keep a `Box<Node>` |
| `event::send<T>()` | Yes, from any thread |
| Anything that must happen on the main thread | `toast::defer(fn)` runs `fn` there during the next poll |

## Tree locks

Each owner has one `std::shared_mutex` that guards the tree's *structure*: parent and child links, nothing else.
`toast::TreeReadLock` takes it shared and `toast::TreeWriteLock` takes it exclusively. `find()` and `search()` take the
read lock, and create, spawn, attach, cache and destroy take the write lock around the link changes only. Lifecycle
callbacks always run outside it, because they call `find()`.

Field data isn't protected by the tree lock at all. That's the schedule's job.

A thread may hold one tree lock at a time, of any owner. A `thread_local` counter in `tree_lock.cpp` checks it, and a
second lock asserts with "A thread asked for the lock of a node tree while it holds one". The rule exists because a
`shared_mutex` isn't re-entrant: a reader that takes the lock again while a writer is queued deadlocks on most
implementations. So don't call `find()` while you hold a lock yourself. A lock on a null owner (a node not in any
tree) does nothing.

## Getting back to the main thread

From a pool job, `toast::defer(fn)` queues a `_detail::Defer` event; the engine's own listener runs `fn` on the main
thread during the next `event::pollEvents()`. Settings writes are queued from any thread too and applied at the top of
the next frame by `params::Registry::applyPending()`, so a param never changes in the middle of a frame.

## Where to start reading the code

| To understand | Open |
|---|---|
| The pool, its two queues, `lpPush`, `waitIdle` | `engine/src/toast/thread_pool.cpp`, `thread_pool.hpp` |
| Building the schedule: components, bridging, Tarjan, waves | `TickScheduler::compute()` in `engine/src/toast/world/tick_scheduler.cpp` |
| Cutting a wave into jobs, the plan cache | `planWave()` and `planFor()` in the same file |
| Running a phase, lifecycles in parallel | `TickScheduler::runPhase()` and `runLifecycle()`, same file |
| The executor: helpers, claims, batches, grace periods | `engine/src/toast/world/wave_executor.cpp` |
| The knobs and their ranges | `engine/src/toast/world/world_params.hpp`, `engine/src/toast/scripting/scripting_params.hpp` |
| When the schedule is recomputed | `World::computeDependencyGraph()` callers in `engine/src/toast/world/world.cpp` |
| Tree locks and the one-lock rule | `engine/src/toast/world/tree_lock.cpp` |
| Cross-interpreter calls | `engine/src/toast/scripting/script_dispatch.cpp` |
| `toast::defer` | `engine/include/toast/events/defer.hpp` |

Next: @ref arch_events

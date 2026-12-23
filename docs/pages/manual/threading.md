@page manual_threading Threading for gameplay code

@tableofcontents

Most of Toast Engine runs on one thread, and you can write most of a game as if all of it did. The exception is the part
that matters most for speed: node tick functions. Those run on every core at once, in *waves*, and the rules for what
a tick may touch follow from that. This page is the user's side of it. It covers which of your callbacks run where,
what you can do from a tick, how to run your own jobs on the pool and get the results back, and the races people
actually hit, with fixes.

How the engine builds waves and runs them is on @ref arch_threading, and @ref manual_ticking
explains dependencies and the schedule. This page links to both instead of repeating them.

## Two kinds of thread

There are two kinds of thread you'll write code for.

The **main thread** is whichever thread calls `toast_tick()`. It runs the frame: events, extension hooks, layers,
settings changes, asset housekeeping, fixed steps. In the player it's the program's first thread. In the editor it's
a background thread the C# app starts (`ToastEngine.TickLoop`), not the UI thread. Everything the docs mark
\mainthread means this thread.

The **pool workers** are `toast::ThreadPool`'s threads, one per hardware thread, named `ThreadPool::worker-0` and up.
They run the waves of node ticks and your own jobs. Asset loading and the logger use them too.

The main thread helps with waves too, so during a tick phase it's one more worker. That's an implementation detail
you shouldn't rely on in either direction: a tick may run on the main thread or on a worker, and you can't tell
which from inside it.

## Where your code runs

| Your code | Thread | Runs in parallel with |
|---|---|---|
| Node `earlyTick()`, `tick()`, `fixedTick()`, `lateFixedTick()`, `lateTick()` | Wave workers | Every other node in the same wave |
| Node `fixedTick()` with `time.fixed.parallel` off | Main thread, one node at a time | Nothing |
| Node `load()` | Loader thread or pool | Other loads |
| Node `init()` | Loader thread | Other loads |
| Node `begin()`, `end()`, `destroy()` | Main thread | Nothing, unless the tree is big and scripted (below) |
| Node `onEnable()`, `onDisable()` | Wherever `enabled(bool)` was called | Whatever that thread overlaps |
| Extension `earlyTick()`, `tick()`, `fixedTick()`, load and unload hooks | Main thread | Pool jobs only |
| Layers | Main thread | Pool jobs only |
| Event listener callbacks | Main thread, during `event::pollEvents()` | Pool jobs only |
| `event::ThreadListener` callbacks | The thread that polls that listener | Anything |
| Signal callbacks | The thread that called `fire()` | Whatever the firing thread overlaps |
| `toast::defer(fn)` | Main thread, at the next event poll | Pool jobs only |
| Settings `onChange` callbacks | Main thread, at the top of the frame | Pool jobs only |
| Your `ThreadPool` jobs | Pool workers | Everything |
| Editor `IWorkspaceTool`, `INodeHandles` | Main (tick) thread | Pool jobs only |
| Editor C# extensions | Avalonia UI thread | The whole engine |

Two lines in that table cause most surprises. Signal callbacks run on the thread that fires the signal, so a signal
fired from a tick runs its listeners on a wave worker, in the middle of the wave. And `onEnable()` runs wherever
the enable happened, so enabling a node from a tick runs its `onEnable()` on a worker.

The `begin()` and `end()` line has one exception: when a tree has at least `scripting.parallel.min_lifecycle_scripts`
(16) scripted nodes across two or more interpreters, the scripts of one depth level run in parallel. C++ lifecycle
functions still run serially. @ref manual_ticking has the details and the `TOAST_SERIAL_LIFECYCLE=1` switch.

### One frame, by thread

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant M as Main thread
  participant W as Pool workers
  M->>M: Time, apply settings, console
  M->>M: Events: pollEvents(), defer() callbacks, queued Lua calls
  M->>M: Extensions earlyTick()
  M->>M: World: free destroyed nodes, adopt loads, rebuild schedule if dirty
  par early_tick waves
    M->>W: wave 0, wave 1, ...
  end
  M->>M: transform sync
  par tick waves
    M->>W: wave 0, wave 1, ...
  end
  loop each fixed step
    M->>W: fixed_tick waves
    M->>M: extensions fixedTick(), then layers
  end
  par late_fixed_tick and late_tick waves
    M->>W: waves
  end
  M->>M: Extensions tick(), layers, assets, cleanup
  Note over W: your ThreadPool jobs run whenever a worker is free,<br/>across all of these
</pre>@endhtmlonly

Structural changes all happen at one point: the top of `World::tick()`, on the main thread, before any wave. That's
where last frame's destroyed nodes are freed and finished loads are adopted. The schedule is recomputed there too,
if anything flagged it. So a node that's alive when a tick phase starts stays alive until the phase ends. That single fact is
what makes most of the rules below safe.

## Inside a tick

Your tick shares the frame with every other node in its wave. Nobody else in the wave touches your node's fields, so
you can read and write those freely. For everything else:

| From a tick you want to... | Do this | Why |
|---|---|---|
| Read a node you depend on | Just read it | It finished in an earlier wave (`addDependsOn()`, `parent()`) |
| Read a node you don't depend on | Add `addDependsOn()` in `init()`, or accept a torn read | It may be writing right now |
| Change another node's fields | Send an event, or make it depend on you and let it read | Writing another node mid-wave is a data race |
| Find nodes | `find()`, `search()`, `childrenOfType()`, `childrenSnapshot()` | They take the tree's read lock |
| Iterate your own `children()` | Fine if nobody spawns under you; otherwise `childrenSnapshot()` | `children()` takes no lock |
| Create a child | `create()`, `spawn()` | They take the write lock briefly; the new node ticks from next frame |
| Destroy a node, load a level | Send `DestroyNode`, `LoadNode` | `World` is main thread only, except `loadNode()` |
| Call a main-thread-only API | `toast::defer(fn)` | Runs `fn` on the main thread at the next poll |
| Log, draw debug shapes, send events | Just do it | All thread-safe |
| Change a setting | Set it | Writes are queued and applied at the top of the next frame |
| Read a setting | Read the field | It only changes at the top of the frame, before any tick |
| Use a gizmo | Don't | Gizmos are main thread only |
| Keep a node for later | Store a `Box<T>` | A `Node&` or `Node*` dangles once the node is freed |
| Wait for a pool job | Don't block; check the future next frame | Blocking a worker can stall the wave |

\note A dependency added with `addDependsOn()` outside `init()` isn't ignored, it just takes effect late: the world
flags the schedule and rebuilds it at the top of the next frame. For the rest of the current frame the two nodes may
still share a wave.

### Signals fire on your thread

This is the race that's easiest to write without noticing. A `signals::Signal` calls its listeners immediately, on
the thread that calls `fire()`:

```cpp
void Enemy::tick() {
	if (m_health <= 0.0F && !m_dead) {
		m_dead = true;
		died.fire();    // every listener runs right here, on this wave worker
	}
}
```

If a `ScoreBoard` node is connected to `died` and its listener does `m_score += 100`, that write happens on the
enemy's thread while the scoreboard may be ticking on another one. Two enemies dying in the same wave write `m_score`
at the same time. Pick one of these:

- Make the listener depend on the emitter: `addDependsOn(enemy)` in the scoreboard's `init()`. Then the scoreboard
  never shares a wave with that enemy. It doesn't help when many enemies fire into one scoreboard, because the
  enemies still share waves with each other.
- Make the listener only record the fact (`m_pending_kills.fetch_add(1)` on a `std::atomic<i32>`) and apply it in its
  own tick.
- Fire from the main thread: `toast::defer([self = toast::Box<Enemy>(this)] { if (self) self->died.fire(); });`
- Use an event instead of a signal for game-wide news. Events are delivered on the main thread.

Signals connected in the editor's Signals panel follow the same rule. They're plain function calls; the editor
doesn't make them thread-safe.

### Shared state in your extension

Anything that isn't a node field is yours to protect. A static registry that every `Spawner` pushes into from its
tick, a cache keyed by mesh, a counter: these are shared by every worker. Use a mutex, an atomic, or per-node buffers
merged later on the main thread. Declare mutexes with the lock-profiling macro so contention shows up in Tracy:

```cpp
#include <toast/lock_profiling.hpp>

class NavRegistry {
public:
	void add(toast::UID agent, glm::vec3 goal) {
		std::scoped_lock lock(m_mutex);
		m_requests.push_back({agent, goal});
	}

private:
	TOAST_LOCKABLE(std::mutex, m_mutex, "Nav requests");
	std::vector<Request> m_requests;
};
```

The cheapest fix is often to not share. Collect per node during the tick, and let one main-thread pass (an extension
`tick()` or a layer) gather the results after the waves.

## Tree locks

The tree lock guards *structure*, meaning which node is whose parent and child, and nothing else. Each node owner (the
world, each editor workspace) has one `std::shared_mutex`. `find()` and the other queries take it shared. `create()`,
`spawn()`, attach and destroy take it exclusive, only around the link changes. Your node's fields are never protected
by it.

You'll rarely take one yourself. The one case is walking `children()` (which doesn't lock) while another thread could
spawn under the same parent:

```cpp
#include <toast/world/tree_lock.hpp>

void Squad::tick() {
	const toast::TreeReadLock lock(*this);
	for (const toast::Box<toast::Node>& member : children()) {
		// fine while the lock is held: nobody can add or remove children
		// NOT fine: find(), parent(), create(), anything that walks the tree
	}
}
```

`childrenSnapshot()` does the same thing without the lock-holding rules: it copies the list under the lock and hands
you the copy. Prefer it unless the copy is too expensive.

A thread may hold **one** tree lock at a time, of any owner. A second one asserts with:

```
A thread asked for the lock of a node tree while it holds one
```

The rule exists because `std::shared_mutex` isn't re-entrant. A reader that takes the lock again while a writer is
waiting deadlocks on most platforms, and with several owners two threads could take each other's locks in opposite
orders. One lock per thread rules both out. It also means you can't call `find()`, `parent()` or `create()` inside a
locked block, since they lock too. `TreeWriteLock` exists for owner implementations; gameplay code has no reason to
use it. A lock on a node that isn't in any tree (null owner) does nothing.

## Getting back to the main thread

`toast::defer(fn)` queues `fn` as an event. The engine runs it on the main thread during the next
`event::pollEvents()`, which is near the start of the next frame, before any tick:

```cpp
#include <toast/events/defer.hpp>

void Turret::tick() {
	if (m_overheated && !m_reported) {
		m_reported = true;
		toast::defer([self = toast::Box<Turret>(this)] {
			if (!self.exists()) {
				return;    // destroyed before the frame came round
			}
			hud::showWarning(std::string(self->name()) + " overheated");    // main-thread-only API
		});
	}
}
```

Capture a `Box`, never `this`. The deferred function runs a frame later, and the node may be gone by then. Checking
`exists()` on the main thread is reliable, because nodes are only freed at the top of `World::tick()`, also on the
main thread.

Deferred calls run in the order they were queued, interleaved with other events. A `defer()` from inside a deferred
function runs next frame, not in the same poll. Lua has the same function as a global, `defer(fn)`; see
@ref scripting_overview_globals.

## Your own jobs: the thread pool

For work that doesn't belong to one node's tick (pathfinding for many agents, building a mesh, baking a lightmap),
push it to the pool. @ref manual_time covers the API; here's how to use it from gameplay without races.

```cpp
#include <toast/thread_pool.hpp>

void Terrain::tick() {
	if (m_rebuild && !m_job.valid()) {
		m_rebuild = false;
		m_job = toast::ThreadPool::push([heights = m_heights] {    // copy the input
			return buildMesh(heights);                            // runs on a worker
		});
	}
	if (m_job.valid() && m_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
		applyMesh(m_job.get());    // our own field, our own tick: safe
	}
}
```

The pattern is to copy the input into the job and never let the job touch a node. Pick the result up in a later tick
by polling the future with a zero timeout. Polling never blocks, so the wave isn't held up. `get()` rethrows anything
the job threw.

### Normal or low priority

| | `push()`, `pushRaw()` | `lpPush()`, `lpPushRaw()` |
|---|---|---|
| Starts | As soon as a worker is free | Only when the normal queue is empty |
| Workers at once | All | At most half (at least one) |
| Waited for when a play session in the editor stops | No | Yes |
| Waited for at engine shutdown | Yes | Yes |
| Good for | Work this frame or the next needs | Work that can take seconds |

The third row matters in the editor. When a play session ends, `PlayWorkspace`'s destructor calls
`ThreadPool::waitLowPriorityIdle()` before it tears down the scheduler and the tree. A low-priority job that still
holds a `Box` into the play tree, or calls back into it with `defer()`, is guaranteed to finish first. A normal job
isn't, so a normal job that outlives the play session and touches the play tree is a use-after-free. Push long game
jobs that touch the world with `lpPush()`.

The flip side is that the wait covers *every* low-priority job, the editor's asset imports included. If you press
Stop during a big import, the editor waits for the import queue to drain. That's deliberate but surprising the first
time.

Nothing waits when the world swaps levels at runtime or when your extension is hot reloaded. If your jobs can outlive
either, keep their futures and wait for them (from the main thread) in your unload hook, or make them check a
cancellation flag.

### Rules that keep the pool alive

- Never call `waitIdle()` from a job or a tick. The calling worker counts as busy, so the pool never becomes idle.
  `waitLowPriorityIdle()` returns at once on a worker, so it's harmless there, but also useless.
- Don't block a tick on a future. Your worker sits idle while the job you're waiting for queues behind other work.
- A job pushed with `pushRaw()` that throws terminates the process. Catch inside, or use `push()`.
- `ThreadPool::onWorkerThread()` tells you whether you're on a worker, if a function can be called from both.
- Read settings from a job with `param.snapshot()`, not the field. The field is written at the top of the frame on
  the main thread, and a long job can straddle that.

## Lua and threads

Lua interpreters are single-threaded, so the engine keeps a pool of them, `1 + ThreadPool::workerCount()`, and puts
each node's scripts on exactly one. The wave planner never lets two threads into the same interpreter. From a script's
point of view:

- A script's tick runs on a worker, in parallel with scripts on other interpreters.
- Calling another node's script function is immediate when both share an interpreter, and queued to the end of the
  wave when the other interpreter is busy. `self:interactsWith(other)` in `init()` makes it immediate.
- Globals are per interpreter, not shared. Two scripts can't communicate through a global unless they happen to land
  on the same one, and you can't control that.
- `defer(fn)` works like the C++ one.
- Coroutines are fine, but they stay on their interpreter. There's no way to start a Lua thread.

@ref scripting_overview_interpreters explains placement and groups, and @ref scripting_nodes_calls the call rules.

## Debugging a race

Races in Toast Engine usually look like one of these:

| Symptom | Usual cause |
|---|---|
| A value is sometimes off by one update | Reading a node you don't depend on: you get its value from this frame or last, depending on the wave |
| A counter loses increments | Several ticks or signal listeners writing one field |
| Crash in `std::vector` inside your extension | Shared container pushed to from ticks without a lock |
| Assert `A thread asked for the lock of a node tree while it holds one` | `find()` or `create()` inside a `TreeReadLock` block |
| Freeze when stopping play | A low-priority job that never finishes, or one waiting on the main thread |
| Freeze during a tick | `waitIdle()` or a blocking `future.get()` on a worker |
| Crash after a level change | A pool job holding a `Node*` or `this` |
| The bug disappears with one core | Any of the above; try `TOAST_SERIAL_LIFECYCLE=1` for lifecycle bugs |

Two tools help. Tracy shows each wave as a zone named `Wave #N: <items> items in <jobs> jobs`, so you can see who
shares a wave with whom. And `toast::World::graphviz()` returns the whole schedule as Graphviz source, one cluster per
phase and wave. Nothing in the engine calls it for you; dump it from a console command or a debug key. Run it in
the packaged player: Play in the editor ticks the scene through its own scheduler, so there the World's schedule is
empty and you get five empty clusters.

```cpp
#include <toast/assets/assets.hpp>
#include <toast/world/world.hpp>

void dumpSchedule() {
	const std::string dot = toast::World::graphviz();
	assets::saveBytes("cache://schedule.dot", std::vector<u8>(dot.begin(), dot.end()));
	// then: dot -Tsvg schedule.dot -o schedule.svg
}
```

@image html threading_schedule_graph.svg "World::graphviz() from the Pong player, rendered with dot. (1) Both paddles share wave 1 of tick, so they can run on two workers at once. (2) Pong, the court root with the match script, runs first in wave 0, and the arrows are the dependency every Node3D registers on its transform parent, so the paddles wait for it. (3) The Ball has no tick, only fixed_tick and late_tick, so it shows up in those phases instead"

### Lock profiling

A thread waiting on a mutex looks like a slow zone in a normal capture, so we track locks by default. In any build
with Tracy (`TRACY_ENABLE`, which the SDK's `xmake/tracy_defines.txt` hands to every extension), each mutex declared
with `TOAST_LOCKABLE` or `TOAST_SHARED_LOCKABLE` is a Tracy lockable, and Tracy's lock view shows who held it and how
long the others waited. A build without Tracy gets plain mutexes and pays nothing.

The bookkeeping is a few atomics per lock and unlock. If a hot lock makes that show up, define
`TOAST_NO_PROFILE_LOCKS`, on the engine and on every extension at once (`add_defines("TOAST_NO_PROFILE_LOCKS")`).
Defining it on one side only makes the two disagree about the layout of engine classes like `ThreadPool`.

| Macro | Plain build, or `TOAST_NO_PROFILE_LOCKS` | Tracy build (the default) |
|---|---|---|
| `TOAST_LOCKABLE(type, name, "label")` | `type name` | Tracy lockable named "label" |
| `TOAST_SHARED_LOCKABLE(type, name, "label")` | `type name` | Tracy shared lockable |
| `TOAST_LOCKABLE_BASE(type)` | `type` | The lockable's base type, for parameters and `std::unique_lock<...>` |
| `TOAST_SHARED_LOCKABLE_BASE(type)` | `type` | Same, shared |
| `toast::ConditionVariable` | `std::condition_variable` | `std::condition_variable_any` |

Use `toast::ConditionVariable` with these mutexes, not `std::condition_variable`, because a Tracy lockable isn't a
`std::mutex` and the plain condition variable won't accept it. The engine declares three locks this way: the thread
pool's queue ("Thread pool jobs"), each owner's tree lock ("Node tree") and each Lua interpreter's ownership lock
("Lua state"). More on Tracy is on @ref manual_logging and @ref manual_memory.

<!-- shot: threading_tracy_locks | Tracy's lock view in a normal Tracy build, showing "Thread pool jobs" and "Node tree" with a few threads waiting on them -->

Next: @ref manual_logging

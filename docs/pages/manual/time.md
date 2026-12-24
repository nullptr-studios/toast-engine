@page manual_time Time, accumulators and the thread pool

@tableofcontents

Three small systems decide when your code runs and how much time it thinks has passed. `Time` is the clock.
`toast::Accumulator` turns the clock's uneven frames into even fixed steps. `toast::ThreadPool` runs work off the
main thread. All three are owned by the engine and created before anything else, so by the time your extension's
`init()` runs they're ready.

## Reading the clock

`Time` lives in the global namespace, not in `toast`. It's one of the oldest classes in the engine and it kept its
spot. Every getter is static:

```cpp
#include <toast/time.hpp>

void Spinner::tick() {
	const f32 dt = static_cast<f32>(Time::delta());
	rotation = glm::angleAxis(glm::radians(speed * dt), glm::vec3(0.0F, 0.0F, 1.0F)) * rotation;
}
```

Writing `toast::Time::delta()` is a compile error. That catches people at least once.

There are two deltas you'll use and one you mostly won't:

| Function | What it is | Use it for |
|---|---|---|
| `Time::delta()` | Last frame's wall time, times the time scale, clamped to `time.max_delta`. Exactly 0 while paused. | Gameplay: movement, timers, cooldowns |
| `Time::rawDelta()` | Last frame's wall time, untouched. Keeps running while paused or slowed down. | Things that ignore pause: UI animation, a debug camera, editor tools |
| `Time::renderDelta()` | Time between the renderer's last two presented frames | Renderer-side animation, the FPS counter |

The rest of the clock is what you'd expect. `Time::frame()` counts simulation frames (the first tick makes it 1),
`Time::uptime()` is seconds since the engine started, `Time::system()` is seconds since the Unix epoch,
`Time::tps()` is `1 / delta()` and `Time::fps()` is `1 / renderDelta()`. Both rates are 0 when their delta is 0, so
`tps()` reads 0 while the game is paused.

Lua gets the same clock under the same name, minus a few C++-only pieces. Script phases don't receive a delta
argument, so a Lua `tick` reads `Time.delta()` itself (see @ref scripting_lifecycle):

| Lua | C++ | Notes |
|---|---|---|
| `Time.delta()`, `Time.rawDelta()`, `Time.renderDelta()` | same | |
| `Time.frame()`, `Time.uptime()` | same | |
| `Time.fps()`, `Time.tps()` | same | |
| `Time.scale()`, `Time.scale(v)` | same | Same trap as below: the setting overwrites it. |
| `Time.paused()`, `Time.pause()`, `Time.resume()` | same | |
| none | `Time::renderFrame()`, `Time::system()`, `Time::snapshot()`, `Time::setMaxDelta()` | C++ only. |

`Time::snapshot()` is for code on another thread that needs several values to agree, a renderer interpolating with
both deltas, say. The `TimeSnapshot` it returns has `delta`, `raw_delta`, `render_delta`, `uptime`, `frame`,
`render_frame` and `paused`, all from the same frame.

The clock is global and starts with the engine, not with your game. `Time::frame()` and `Time::uptime()` don't go
back to zero when you press Play in the editor, so a script that wants "seconds since the level started" has to
remember `Time.uptime()` in `begin` and subtract.

### Pause, scale and the clamp

The simulation delta is computed once per frame, at the very start of `Engine::tick()`:

```
delta = paused ? 0 : min(raw * scale, max_delta)
```

`Time::pause()` and `Time::resume()` flip the pause flag. It takes effect on the next frame's tick, so code that
pauses mid-frame still sees this frame's delta. `Time::scale(0.25)` gives you slow motion, and a scale of 0 freezes
game time without pausing (the difference matters if something checks `Time::paused()`).

The clamp is there for hitches. Without it, a two-second stall while a level loads would hand every node a
two-second step and your character would walk through a wall. With the default `max_delta` of 1/15 s, the worst
frame the game ever sees is about 67 ms long. The game slows down during a hitch instead of jumping.

Both values are settings in the `time` group, and the engine binds them to the clock when it starts, so edits in
the settings panel or the console apply on the next frame:

| Key | Default | Range | What it does |
|---|---|---|---|
| `time.scale` | 1.0 | 0 to 100 | Multiplies `Time::delta()` |
| `time.max_delta` | 1/15 s | 0.001 to 1 | Longest delta one frame may report |
| `time.fixed.rate` | 60 Hz | 15 to 240 | Fixed steps per second |
| `time.fixed.max_steps` | 8 | 1 to 32 | Most fixed steps in one frame |
| `time.fixed.max_burst` | 0.1 s | 0 to 1 | Real-time budget for catch-up steps (advanced) |

Calling `Time::scale()` from code skips the setting's range check. Nothing stops a negative scale, and a negative
delta isn't clamped (the clamp is a `min`), so `Time.scale(-1)` runs every timer backwards. Keep your own values
between 0 and the setting's 100.

The editor's pause button is a different thing from `Time::pause()`. It pauses the play workspace: the workspace
stops ticking its tree, and the engine counts it as no longer advancing (which is also when asset hot reload is
allowed). `Time::delta()` keeps running underneath, because the editor's own camera uses it. So a C++ extension
whose `tick()` moves things by `Time::delta()` keeps moving them while the editor shows "paused"; if that matters,
check the node owner's `isAdvancing()`.

One trap: `Time::scale(v)` called from code is overwritten the next time someone edits `time.scale`, because the
setting pushes its value into the clock on every change. If your game has its own slow-motion system, either own
the setting and set it through @ref manual_settings, or never touch it from the panel.

\hood
`Time` has two writers and any number of readers. `tick()` runs on the main thread and `renderTick()` runs on
whatever thread the renderer presents from, once per presented frame. Each writer publishes its values under its
own sequence lock: it bumps a counter to odd, stores, and bumps it back to even. The single-value getters are one
atomic load each and never block. `Time::snapshot()` returns a `TimeSnapshot` with every value from the same frame,
retrying while either counter is odd or changed under it. The writers never wait for readers, which is the whole
point: a slow render thread can't stall `tick()`.

`Time::paused()` reads the live flag, while `TimeSnapshot::paused` is the flag the last tick saw. They can disagree
for one frame after a `pause()` call.
\endhood

## Fixed steps

Some code wants the same step every time. Physics solvers are the usual example: a spring integrated with a 7 ms
step one frame and a 30 ms step the next behaves differently, and a jump height that depends on the frame rate is a
bug report waiting to happen. For that there's `fixedTick()`.

A node, an extension or an application layer that declares `fixedTick()` gets called zero or more times per frame,
always with the same step length. At the default 60 Hz a game running at 144 FPS sees a fixed step on roughly
every second or third frame, and a game running at 30 FPS sees two per frame.

Inside `fixedTick()` the step length is `toast::Accumulator::fixedDelta()`, not `Time::delta()`:

```cpp
#include <toast/accumulator.hpp>

void Hovercraft::fixedTick() {
	const f32 step = static_cast<f32>(toast::Accumulator::fixedDelta());
	velocity += thrust * step;
	position += velocity * step;
}
```

Reading `Time::delta()` there is a common mistake. It's the frame's delta, so with two steps in one frame you'd
apply the whole frame's worth of motion twice.

This is what it looks like over a few frames at 60 Hz fixed steps (16.7 ms) with uneven frames:

@htmlonly<pre class="mermaid">
gantt
  dateFormat x
  axisFormat %L ms
  section Frames
  frame 1 (10 ms)      :f1, 0, 10
  frame 2 (12 ms)      :f2, 10, 22
  frame 3 (30 ms hitch):f3, 22, 52
  frame 4 (8 ms)       :f4, 52, 60
  section Fixed steps
  step 1 (in frame 2)  :s1, 17, 18
  step 2 (in frame 3)  :s2, 33, 34
  step 3 (in frame 3)  :s3, 50, 51
  section Owed after the frame
  10 ms                :o1, 0, 10
  5.3 ms               :o2, 10, 22
  2.0 ms               :o3, 22, 52
  10 ms                :o4, 52, 60
</pre>@endhtmlonly

Frame 1 owes 10 ms and runs nothing. Frame 2 brings it to 22 ms, runs one step and carries 5.3 ms. The 30 ms hitch
in frame 3 brings it to 35.3 ms, so it runs two steps back to back and carries 2 ms, and frame 4 runs none again. Steps are placed on
the chart where they'd fall in game time; in real time they run at the point in the frame where the engine reaches
the fixed loop.

### How the accumulator decides

Each frame the engine adds `Time::delta()` to a running total, then runs one step for every whole `fixedDelta()`
in it and keeps the remainder for next frame. Two brakes stop a slow machine from making things worse:

1. A frame runs at most `time.fixed.max_steps` steps (8).
2. After the first step, the loop stops once it has spent `time.fixed.max_burst` of real time (0.1 s).

If either brake fires, whatever time is still owed gets thrown away instead of carried over. That's deliberate.
Carrying it would make the next frame longer, which would owe more steps, which would make the frame after it
longer still. That loop is called the spiral of death and it ends with the game frozen. Dropping the debt means the
simulation runs slower than real time for a moment and then recovers. The drop is logged at trace level as `Fixed
step overflow: 0.083 seconds dropped`.

Because `time.max_delta` already caps a frame at 1/15 s, a single hitch is at most four steps at 60 Hz, and the
brakes only matter when the steps themselves are slow.

\htmlonly<pre class="mermaid">
flowchart TD
  A["owed += Time::delta()"] --> B{{"owed >= fixedDelta?"}}
  B -- no --> E["alpha = owed / fixedDelta"]
  B -- yes --> C{{"steps < max_steps and<br/>under max_burst?"}}
  C -- yes --> D["fixedTick() everywhere<br/>owed -= fixedDelta"]
  D --> B
  C -- no --> F["drop what's owed<br/>dropped_time = true"]
  F --> E
</pre>\endhtmlonly

### Smoothing between steps

If a node only moves in `fixedTick()`, it moves in visible jumps whenever the frame rate is higher than the fixed
rate. The fix is to keep the previous fixed state and draw a blend of the two. `toast::Accumulator::alpha()` tells
you how far the clock is between the last step and the next one, as a fraction in `[0, 1)`:

```cpp
void Hovercraft::fixedTick() {
	m_previous = m_simulated;
	m_simulated += velocity * static_cast<f32>(toast::Accumulator::fixedDelta());
}

void Hovercraft::lateTick() {
	position = glm::mix(m_previous, m_simulated, static_cast<f32>(toast::Accumulator::alpha()));
}
```

`toast::Accumulator::frameSteps()` says how many steps ran this frame, which is handy for a debug readout.
Neither is bound to Lua; scripts that need fixed steps declare `fixedTick` and live with the step they're given.

\hood
The engine owns one `Accumulator` and calls its `tick(dt, step)` template once per frame, between the owners'
`tick()` and `lateTick()`. Inside each step it runs, in order, every node owner's `fixedTick()`, every extension's
`fixedTick()`, then the application layers. Nodes go first so a physics extension sees this step's forces.

You can make your own `Accumulator` for a sub-simulation at a different rate, but know that its `tick()` publishes
to the same static `alpha()` and `frameSteps()` the engine's does. The step length always comes from
`time.fixed.rate`, so a second accumulator only differs in when you call it and what you pass as `dt`.
\endhood

## The thread pool

`toast::ThreadPool` is a fixed set of worker threads, one per hardware thread
(`std::thread::hardware_concurrency()`, at least one). The engine makes it before anything else and every API is
static, so you never hold a pointer to it. The workers are named `ThreadPool::worker-0`, `-1` and so on, which is
what you'll see in a debugger and in Tracy. This section is the pool's API; @ref manual_threading is about which
thread your gameplay code is on and how to get back to the main one.

Push a job and you get a `std::future` back:

```cpp
#include <toast/thread_pool.hpp>

auto heightmap = toast::ThreadPool::push([path] { return loadHeightmap(path); });
// ... later, on the main thread
Heightmap map = heightmap.get();
```

An exception thrown inside the job lands in the future and comes out of `get()`. If you don't need a result,
`pushRaw()` skips the `std::packaged_task` and is a bit cheaper, but then an exception escapes on the worker and
takes the process down. Catch inside a raw job.

### Two queues

There's a normal queue and a low-priority one. `push()` and `pushRaw()` use the normal queue. `lpPush()` and
`lpPushRaw()` use the low-priority queue, and its jobs only start when the normal queue is empty. On top of that, no
more than half the workers (at least one) run low-priority jobs at once. Asset imports and baking go there, so a
flood of background work can never take every worker away from frame work.

Use the low-priority queue for anything that can take seconds and nobody is waiting on this frame. Use the normal
queue for work the current frame or the next one needs.

### Waiting

You'll usually wait on a future. Two pool-wide waits also exist, and they're not the same kind of function:

- `ThreadPool::waitLowPriorityIdle()` is static. It blocks until the low-priority queue is empty and none of its
  jobs is running. Called from a worker or with no pool, it returns at once.
- `waitIdle()` blocks until both queues are empty and nothing is running. It's a member function, and only the
  engine holds the pool, so in practice the engine calls it from `Engine::shutdown()` and extensions don't.

`waitIdle()` must only run on the main thread or another non-worker thread. From inside a job it deadlocks: the
calling worker counts as a running job, so the pool never becomes idle while it waits. Nothing guards against this.
If a job needs to wait for other work, have it push a continuation instead, and if you're unsure where you are,
`ThreadPool::onWorkerThread()` tells you.

\note "Main thread" in these docs means the thread that calls `toast_tick()`. In the player that's the program's
main thread. In the editor it's a background thread the C# app starts, not the UI thread. See
@ref arch_threading.

### Jobs and hot reload

Jobs aren't tagged with the module that pushed them. When the engine shuts down it waits for both queues to drain,
but when one extension is hot reloaded it doesn't. A job still queued when your library is unloaded will call into
freed code. If your extension pushes long jobs, keep their futures and wait on them in your unload hook.

Pushing before the pool exists or after it's gone runs the job inline on your thread. The logger depends on that
during early startup and late shutdown; you shouldn't need it.

\hood
`ThreadPool::workerCount()` is the worker count, and `ThreadPool::idleWorkers()` is how many are blocked waiting
right now. It's a hint for deciding whether splitting work is worth it, and it can be stale by the time you act on
it.

Each job runs inside a Tracy zone named `ThreadPool::job()`, and the number of busy workers is plotted as
`ThreadPool::active threads`. The queue mutex is declared with `TOAST_LOCKABLE`, so in a Tracy build you can
see contention on it (see @ref manual_threading).

The wave executor that ticks nodes in parallel is built on this pool but schedules its own work; it's covered in
@ref manual_ticking.
\endhood

Next: @ref manual_logging

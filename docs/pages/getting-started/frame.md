@page start_frame The frame

@tableofcontents

A game is a loop. Every time round, the engine reads input, lets every node
update itself, steps the physics, and draws a picture. One trip round the loop
is a *frame*, and `Engine::tick()` is the function that runs it. You never call
it yourself, but knowing what it does in which order answers most "why did my
node see the old value?" questions before you have to ask them.

## One frame, start to finish

@dot
digraph start_frame_timeline {
  rankdir=LR; newrank=true; nodesep=0.15; ranksep=0.25;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=10, height=0.9];
  edge [color="#888888", arrowsize=0.6];
  t    [label="1\nTime\nadvances"];
  ev   [label="2\nEvents\nwindow, event queue,\ndefer()"];
  ext1 [label="3\nExtensions\nearlyTick()"];
  et   [label="4a\nearlyTick\nnodes, in waves", color="#E5322D"];
  sync [label="4b\nTransforms\nsynced"];
  tk   [label="4c\ntick\nnodes, in waves", color="#E5322D"];
  fx   [label="5\nfixedTick x N\nnodes, in waves,\nthen extensions\n(physics)", color="#E5322D", style="rounded,filled,dashed"];
  lft  [label="6a\nlateFixedTick\nnodes, in waves", color="#E5322D"];
  lt   [label="6b\nlateTick\nnodes, in waves", color="#E5322D"];
  ext2 [label="7\nExtensions tick()\nthe renderer\ndraws here"];
  as   [label="8\nAssets\nhousekeeping"];
  t -> ev -> ext1 -> et -> sync -> tk -> fx -> lft -> lt -> ext2 -> as;
}
@enddot

The red boxes are where your nodes' code runs, C++ and Lua alike. In words:

1. **Time advances.** `Time.delta()` is fixed for the rest of the frame.
   Settings changed since last frame are applied now, so a value never changes
   halfway through a frame.
2. **Events.** The window turns OS messages (keys, mouse, resize) into engine
   events, then every event sent since last frame is delivered, along with any
   function queued with `defer()`.
3. **Extensions' `earlyTick()`.** Extensions get a word in before the nodes: an
   input extension updates its state here.
4. **The nodes, first pass.** Nodes destroyed last frame are freed, levels that
   finished loading are adopted, then every node's `earlyTick` runs. Then every
   Node3D's transform is synced (local and world values agree again), and then
   every node's `tick` runs.
5. **Fixed steps.** Zero, one or several of them (more below). Each step runs
   the nodes' `fixedTick`, then the extensions' `fixedTick`, which is where a
   physics extension steps its simulation.
6. **The nodes, last pass.** `lateFixedTick` once, then `lateTick`.
7. **Extensions' `tick()`.** The renderer draws the frame from the state the
   nodes left behind.
8. **Assets.** Unused assets are unloaded, and in the editor, changed files are
   picked up for hot reload.

Two consequences are worth remembering. Move something in `earlyTick` and
`tick` sees it already moved, with correct world values, because the transform
sync sits between them. And `lateTick` runs after physics, which makes it the
place for a camera that follows a physics body.

\note `lateFixedTick` sounds like it runs after every fixed step. It doesn't. It
runs once a frame, after the last one.

## Delta time and fixed steps

Frames don't all take the same time. One takes 7 ms, the next 9, and a level
load can make one take 200. So code that moves things multiplies by the frame's
length, `Time.delta()` in Lua and `Time::delta()` in C++:

```lua
function M:tick()
    self.position = self.position + vec3(0, self.speed * Time.delta(), 0)   -- meters a second, along +Y
end
```

`Time.delta()` is in seconds. It's already multiplied by the time scale
(`Time.scale(0.5)` gives slow motion), it's exactly 0 while the game is paused,
and it's clamped to `time.max_delta`, 1/15 s by default. The clamp means a long
hitch makes the game slow down for a moment instead of teleporting everything
by two seconds' worth of movement. For things that should ignore pause and
slow motion, like a menu animation, use `Time.rawDelta()`.

Some code wants the *same* step every time. Physics is the usual case: a spring
integrated with 7 ms one frame and 30 ms the next behaves differently, and a jump
that's higher at 144 FPS than at 30 FPS is a bug. That's `fixedTick`. The engine
keeps a running total of time owed, and every frame runs one fixed step for each
whole step that fits, at `time.fixed.rate` steps a second (60 by default). At
144 FPS, most frames run no fixed step and some run one. At 30 FPS, every frame
runs two.

| | `tick` | `fixedTick` |
|---|---|---|
| How often | Exactly once a frame | Zero or more times a frame, 60 a second on average |
| Step length | Whatever the frame took: `Time.delta()` | Always the same: `toast::Accumulator::fixedDelta()` in C++ |
| Threads | Workers, in parallel | Main thread, one node at a time |
| Use it for | Almost everything | Forces and anything that must stay in lockstep with physics |

Don't read `Time.delta()` inside `fixedTick`. It's the frame's delta, so with two
steps in one frame you'd apply the whole frame's movement twice. Lua has no
binding for the fixed step length yet; it's `1 / time.fixed.rate`, so 1/60 s
unless someone changed the setting.

## Ticking in parallel

Here's the part that's different from most engines. Toast Engine runs node ticks in
parallel, on every core, without you splitting the game into "systems". A level
with a thousand ticking nodes on an eight-core machine runs eight of them at a
time.

It can do that because it schedules nodes in *waves*. Nodes in one wave run at
the same time on different threads. A wave starts only when the previous one is
done. The engine puts a node in a later wave than every node it *depends on*,
and you declare those dependencies.

Say the player, an enemy and a door all tick on their own, and the camera reads
the player's position every frame to follow it:

@dot
digraph start_frame_waves {
  rankdir=LR; newrank=true;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=10];
  edge [color="#E5322D", fontname=Helvetica, fontsize=9, fontcolor="#cccccc"];
  subgraph cluster_w0 { label="wave 0: in parallel"; fontname=Helvetica; fontcolor="#cccccc"; color="#555555"; style=rounded; Player; Enemy; Door; }
  subgraph cluster_w1 { label="wave 1"; fontname=Helvetica; fontcolor="#cccccc"; color="#555555"; style=rounded; Camera; }
  Player -> Camera [label="Camera depends\non Player"];
}
@enddot

Without the dependency, the camera could land in wave 0 and run *at the same
moment* as the player, on another thread. It would read the player's position
while the player is writing it, and get last frame's value, this frame's value,
or half of each. It works on your machine, jitters on someone else's, and is
miserable to track down. With the dependency, the player has finished by the
time the camera reads it.

Declaring one is a line in `init`:

```lua
function M:init()
    self._player = self:find("world/Player")
    if self._player then
        self:addDependsOn(self._player)   -- Player ticks before me, every phase
    end
end
```

In C++ it's `addDependsOn(*player)`. Do it in `init`: the schedule is built
when the tree goes live, so a dependency added then is in place from the first
frame. Added later, it only counts once the schedule is next rebuilt.

Some come for free. A Node3D always ticks after its transform parent, so a
child that reads its parent's position is safe. Getting your parent adds one
too: the first time you call `parent()`, from C++ or Lua, the engine makes you
tick after the node it hands you.

Finding a node any other way (`find`, `search`, a node slot in the Inspector)
only gives you a handle. If you're going to read that node from a tick, follow
the `find` with an `addDependsOn`, as the example does.

The rules for code in a tick:

- Read and write your own node however you like.
- Read another node only if you depend on it. `parent()` sets that up for you;
  after `find()` or `search()` you call `addDependsOn` yourself.
- Don't write another node's fields. Let it change itself: send it an event,
  fire a signal, or have it depend on you and read your value.
- Don't add or remove nodes from a tick. Wrap that in `defer()` so it runs at
  the start of the next frame.

There's a second, Lua-only knob, `interactsWith(other)`. Lua interpreters can
only run one thing at a time, so when your script calls a function on another
node's script during a tick, both have to run on the same thread. If they don't,
the call is queued until the end of the wave (and the log tells you so).
`interactsWith` puts the two on one job so the call goes through at once. It
doesn't order them; use `addDependsOn` for that.

\note `fixedTick` follows the same rules. Each fixed step runs it in waves, in
the same order as `tick`, and the physics extension steps after the last wave.
If your nodes call into a library that isn't thread-safe from `fixedTick`, turn
off **Parallel fixed tick** in the Time settings (`time.fixed.parallel`) and it
runs one node at a time on the main thread instead.

## Going deeper

- @ref manual_ticking covers how dependencies become waves, how a wave runs on the
  thread pool, tree locks, and profiling the schedule.
- @ref manual_time covers the clock, pause and scale, and the fixed-step accumulator
  with its limits and smoothing.
- @ref scripting_lifecycle covers every callback from Lua, its thread, and what to put
  where.
- @ref arch_threading covers the threads the engine runs and who owns what.

Next: @ref start_events

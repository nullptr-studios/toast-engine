@page tutorial_physics 12. A physics system

@tableofcontents

A physics engine is three loops wearing a trench coat. One advances every body
by a fixed slice of time. One finds which bodies might be touching. One pushes
the touching ones apart. Everything else (rotation, friction, joints, sleeping,
continuous collision) is refinement of those three, and the hard part of
putting them in a game engine isn't the math. It's *when* each loop runs,
*which thread* runs it, and how the result gets back to nodes that the
renderer reads at a different rate.

This tutorial builds **Mini Physics**: falling, bouncing, axis-aligned boxes.
The math is deliberately simple so the page can spend its time on the engine
side: a node type that registers itself, a fixed-step simulation driven by
the engine's accumulator, integration spread across worker threads with the
wave executor, a sort-and-sweep broadphase, and interpolated write-back so the
motion looks smooth at any frame rate.

The finished project is in `docs/examples/physics/`. You should know how to
make a node type (@ref tutorial_node_type) and an extension with settings
(@ref tutorial_extension).

@image html physics_result.svg "Five RigidBox nodes a moment into play, paused. (1) The boxes, each with a Cube MeshNode child; three of them landed in a stack. (2) The static Floor and the five boxes in the Hierarchy. (3) The velocity of Box3, at the top of the stack, written back by the simulation every frame"

## The shape of it

@dot
digraph minphys {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [fontname=Helvetica, fontsize=9, color="#888888", fontcolor="#aaaaaa"];

  node_ [label="RigidBox node\nhalf_extents, velocity,\nrestitution, is_static", color="#E5322D"];
  pending [label="pending / removed\n(mutex)"];
  bodies [label="Body list\nposition, previous, velocity"];
  integ [label="integrate\n(wave executor,\nall workers)"];
  broad [label="broadphase\nsort and sweep on x"];
  resolve [label="resolve\npush out, bounce"];
  present [label="present\nmix(previous, position, alpha)"];

  node_ -> pending [label="begin() / end()\nany thread"];
  pending -> bodies [label="adopt at the\nstart of a step"];
  bodies -> integ -> broad -> resolve -> bodies [label="fixedTick,\nevery step"];
  bodies -> present [label="tick, every frame"];
  present -> node_ [label="world_position,\nvelocity", color="#E5322D", fontcolor="#E5322D"];
}
@enddot

The node is a *view* of a body, not the body itself. The simulation keeps its
own list of `Body` structs, steps them at a fixed rate, and only writes the
result back to the nodes once per frame. That split solves three problems at
once. Nodes tick on many threads, so the simulation can't safely read them
mid-step. The fixed rate and the frame rate differ, so the node's position has
to be blended between steps anyway. And a flat array of structs is what the
step loops want to iterate over.

## Step 1: the node

@snippet physics/src/minphys/rigid_box.hpp node

`[[ToastNode]]` makes the reflection generator register it, with an icon
and a color for the hierarchy. Each `[[Reflect]]` field shows in the
inspector: `Unit` adds the unit after the number, `Range(0, 1)` keeps
`restitution` between 0 and 1. `RigidBox` derives from `toast::Node3D`, so it
has a transform, and Toast Engine is Z-up: gravity pulls along -Z.

`MINPHYS_API` is the export macro the build makes from the manifest's
`namespace`. It's on the class so another extension (your game) can use
`RigidBox` directly.

## Step 2: joining and leaving the simulation

@snippet physics/src/minphys/rigid_box.cpp lifecycle

The engine finds `begin` and `end` by name (they're not virtual), and calls
them when the node's tree goes live and when it comes down. `box()` returns
the node's own `Box<Node>`, a ref-counted handle that knows when the node is
gone, and `.as<RigidBox>()` makes it typed.

Neither call touches the body list directly. `begin` can run on a loader
thread while the simulation steps on the main thread, so both only queue
their request under a mutex, and the next step applies them:

@snippet physics/src/minphys/simulation.cpp adopt

Three details there carry more weight than their size suggests:

- **Scale is baked in at adoption.** `half_extents * world_scale` is read
  once. Scaling a box after it joined doesn't change its collider. A real
  engine watches for transform changes; this one doesn't.
- **Dead boxes drop out.** If a whole owner goes away (an editor tab closes)
  its nodes can be destroyed without `end` reaching us in time. `exists()`
  catches those.
- **`advancing` keeps the editor honest.** Extensions tick in the editor too,
  including `fixedTick`, so without this check every box in every open scene
  tab would fall the moment you opened it. `isAdvancing()` is true for the
  World in a game and for a workspace that's playing, and false for a tab
  you're editing. @ref manual_world explains owners.
- **The owner is kept too.** Pressing Play doesn't move the editing tab's
  boxes into the game; it makes a second copy of the scene in a play
  workspace, and both copies run `begin`. So while you play, the simulation
  holds every box twice: the frozen originals and the falling copies. The
  broadphase only pairs boxes that share an owner. Without that check each
  falling box lands on the frozen copy of the box below it, one meter down,
  and stays there. The first version of this example had exactly that bug.

## Step 3: the fixed step

The extension hooks the simulation into the frame:

@snippet physics/src/minphys/minphys_extension.cpp extension

`fixedTick` runs once per fixed step, and the engine decides how many steps a
frame gets. `tick` runs once per frame, after every node has ticked. Here is
what that looks like over a few frames at 144 fps with the default 60 Hz
fixed rate:

@htmlonly<pre class="mermaid">
gantt
  dateFormat x
  axisFormat %L ms
  section Frames (144 fps)
  frame 1 :f1, 0, 7
  frame 2 :f2, 7, 14
  frame 3 :f3, 14, 21
  frame 4 :f4, 21, 28
  frame 5 :f5, 28, 35
  section Fixed steps (60 Hz)
  step 1 :s1, 0, 17
  step 2 :s2, 17, 33
  section present() alpha
  0.42 :a1, 7, 8
  0.84 :a2, 14, 15
  0.26 :a3, 21, 22
  0.68 :a4, 28, 29
</pre>@endhtmlonly

Most frames run no step at all; some run one. Each frame, `present` blends
between the last two step results by `alpha`, the fraction of a step that has
built up since the last one. Without that blend, boxes would visibly stutter:
two frames at the same position, then a jump.

| Setting | Default | What it does |
|---|---|---|
| `time.fixed.rate` | 60 | Steps per second. `Accumulator::fixedDelta()` is `1 / rate`. |
| `time.fixed.max_steps` | 8 | Most steps one frame may run. |
| `time.fixed.max_burst` | 0.1 s | After the first step, stop running steps once this much real time has gone. |
| `time.max_delta` | 1/15 s | Frame delta cap, applied before the accumulator sees it. |

\hood
When either brake fires, the time still owed is *dropped*, not carried into
the next frame. The simulation slows down for a moment instead of trying to
catch up and spiralling into ever longer frames. `Accumulator::tick` returns
a `StepResult` that says whether that happened (`dropped_time`,
`time_budget_reached`), and the engine's own accumulator publishes `alpha()`
and `frameSteps()` for everyone. If you run your own `Accumulator` for a
sub-simulation at a different rate, know that it overwrites those shared
values too. @ref manual_time has the details.
\endhood

## Step 4: settings

@snippet physics/src/minphys/settings.hpp settings

Gravity is a project setting, editable in **Project Settings** and from the
console (`set minphys.gravity 0 0 -1.62` for the Moon). `paused` is a debug
setting that stops stepping without unloading anything, handy for looking at
a pile of boxes mid-fall.

Reading `settings().gravity` once per step is fine: settings are applied at
the start of a frame, before any step runs, so the value can't change during
one.

## Step 5: a step, in order

@snippet physics/src/minphys/simulation.cpp step

Adopt, integrate, find pairs, resolve. Each phase finishes before the next
starts, so none of them needs a lock.

## Step 6: integrate on every core

Integration is the textbook parallel loop: every body's update reads and
writes only that body. The engine already has a scheduler that spreads work
over its thread pool with the calling thread helping, the *wave executor*
that runs node ticks, and you can hand it your own jobs:

@snippet physics/src/minphys/simulation.cpp integrate

A `WaveJob` is a list of item indices that must run in order on one thread.
Jobs with Lua interpreters attached ("scripted" jobs) can only have one
thread inside them at a time, which is how node ticks keep each Lua VM
single-threaded. Ours touch no Lua, so each is a *plain* job of exactly one
item, and any worker may take any of them.

| `runJobs` argument | Ours | Meaning |
|---|---|---|
| `jobs` | one plain job per body | Scripted jobs (non-empty `interpreters`) must come first. |
| `item_count` | `m_bodies.size()` | Total items across all jobs. |
| `run_item` | the lambda | Called once per item index, from any thread. It only has to outlive the call, which it does. |
| `options.non_blocking` | `false` | `true` is for tick waves, where a worker that finds a Lua VM busy moves on. Work that has to finish, like ours, uses `false`. |
| `options.label` | `"minphys integrate"` | The zone name in the profiler. |

`runJobs` returns when every item has run. Workers grab plain jobs in batches
of up to 32, and the calling thread joins in if no helper starts within a
short grace period (`world.scheduler.grace_idle`, 2000 µs, when workers are
idle; `world.scheduler.grace_busy`, 150 µs, when they're all busy), so a
small wave never waits on a cold pool.

\warning `runJobs` lives in `toast::_detail`. It's exported and stable enough
that the engine's own systems use it, but it isn't promised API, and its
signature may change. The public alternative is `toast::ThreadPool::push`,
which is what mafia-physics uses for its broadphase.

\note For a few hundred boxes, the parallel version is *slower* than a plain
loop: semi-implicit Euler is a few multiply-adds, and handing out jobs costs
more. Time both versions in the profiler with a few thousand boxes and you'll
see where the crossover is on your machine. The point here is how to use the executor; reach for it when
per-item work is heavy (narrow phase, animation, AI).

The integration itself is semi-implicit Euler: update velocity from gravity,
then position from the *new* velocity. It's one line different from plain
(explicit) Euler and much more stable, because a falling body's energy
doesn't creep up step after step.

## Step 7: broadphase, sort and sweep

Testing every pair of boxes is n² tests. A broadphase cuts that down to the
pairs that might touch. Sort and sweep (also called sweep and prune) is the
simplest one that works well: sort the boxes by their left edge on one axis,
then walk the list; each box only needs testing against the boxes that start
before it ends.

@snippet physics/src/minphys/simulation.cpp broadphase

@dot
digraph sweep {
  rankdir=LR;
  node [shape=box, style="filled", fontname=Helvetica, fontsize=10, fontcolor="#eeeeee", color="#555555", height=0.3];
  edge [style=invis];
  a [label="A  [0.0 ... 1.0]", fillcolor="#2b2a2a"];
  b [label="B  [0.6 ... 1.6]", fillcolor="#383637"];
  c [label="C  [1.2 ... 2.2]", fillcolor="#2b2a2a"];
  d [label="D  [3.0 ... 4.0]", fillcolor="#383637"];
  a -> b -> c -> d;
  note [shape=note, fillcolor="#1f1d1e", label="A tests B (0.6 < 1.0), then C starts at 1.2 > 1.0: stop.\nB tests C, then D starts at 3.0 > 1.6: stop.\nC tests D: stop at once. 3 tests instead of 6."];
}
@enddot

The early `break` is where the speed comes from: because the list is sorted
by left edge, the first box that starts after `i` ends means every later one
does too. We skip pairs where neither box can move, so a floor made of
many static boxes costs nothing, and pairs from different trees, so the
editing tab's boxes never touch the play copies. The y and z overlap test finishes the job:
two boxes overlap only if they overlap on all three axes.

Sweeping on x works when the world is spread out along x. A tall stack of
boxes all at the same x defeats it, since every box overlaps every other on
that axis. Real engines pick the axis with the most spread each step, or use
a tree (mafia-physics uses an AABB tree).

## Step 8: resolve

@snippet physics/src/minphys/simulation.cpp resolve

For each overlapping pair, push the boxes apart along the axis where they
overlap least. That's always the shortest way out, and for boxes resting on
a floor it's the vertical axis, which is what makes stacking work at all.
When both boxes can move, each takes half. Then, if a box was moving into
the other along that axis, its velocity on that axis flips and shrinks by the
restitution: 0 stops dead, 1 bounces forever.

This is one pass, in pair order, with no iterations. A box pushed out of one
neighbor can end up inside another, and a tall stack jitters. Real solvers
iterate (sequential impulses, typically 4 to 10 passes), and they resolve
velocities and positions separately. That's the first thing to add if you
take this further.

## Step 9: present

@snippet physics/src/minphys/simulation.cpp present

This runs in the extension's `tick`, after every node has ticked and on the
main thread, so writing node fields is safe. Writing `world_position` (rather
than the local `position`) means a box parented under a moving node still
lands where the simulation put it; the node works out its local transform at
the next transform sync. For bodies that also rotate, `Node3D::applyWorldPose`
sets position and rotation together on a fast path, and it's what
mafia-physics calls.

Writing `velocity` back is for the inspector: select a falling box during
play and you can watch it. It's one-way. A script that sets `velocity` on a
box that's already simulating has no effect, because the next `present`
overwrites it. Accepting pushes from gameplay code needs an API on the
simulation (an impulse queue, like the pending list), which mafia-physics
has.

## Step 10: try it

Add the extension to your project, then build a small scene:

1. A `RigidBox` called **Floor** at `(0, 0, -0.5)` with `half_extents` of
   `(10, 10, 0.5)` and `is_static` on.
2. Five `RigidBox` nodes at heights 1 to 9 with small x offsets, so they land
   on each other off-center. Give one a `restitution` of 0.9.
3. Give them meshes as children (any cube, scaled to twice the half extents)
   so you can see them.
4. Press Play.

Nothing moves while you're editing, which is the `advancing` check at work.
In play mode, the boxes fall, bounce and settle. When you stop, the play
workspace is destroyed, every box's `end` queues its removal, and the
editing tab still shows the scene as you built it.

The extension also binds two Lua functions for a debug overlay or a test:

```lua
print(minphys.body_count(), minphys.pair_count())
```

@image html physics_profiler.svg "One minphys integrate wave with 8000 boxes, about 190 microseconds long, showing four of the workers. (1) The engine thread is inside ExtensionManager::fixedTick the whole time. (2) The first worker to wake starts on the boxes, and the others join as they wake, so the starts form a staircase. (3) The last of them joins 70 microseconds later. (4) ThreadPool::active threads climbs with them and falls once the boxes run out"

## Going further

Each limitation on this page is a chapter in a real physics engine.
mafia-physics, a complete physics extension for Toast Engine, is a good one to read
next to this tutorial:

| Mini Physics | mafia-physics (`src/physics/`) |
|---|---|
| Axis-aligned boxes only | Boxes, spheres, capsules, voxel shapes, with rotation (`shape.hpp`, `narrow_phase.cpp`) |
| Sort and sweep on x | An AABB tree, refit as bodies move, queried in parallel with `ThreadPool::push` (`aabb_tree.cpp`, `broad_phase.cpp`) |
| One-pass push-out | Contact manifolds and an iterative solver (`manifold.cpp`, `simulator.cpp`) |
| | Joints (`joint_solver.cpp`), triggers and contact events (`contact_events.hpp`) |
| | Raycasts and shape queries for gameplay code (`raycast.cpp`, `shape_query.cpp`) |
| | Destruction of voxel nodes: fracture, fragments and debris (`destruction.cpp`, `debris.cpp`) |
| Two Lua counters | A full Lua API (`physics_lua.cpp`) and a performance tool in the editor (`editor/PhysicsPerfTool.cs`) |

- @ref manual_ticking. The frame, waves and tree locks in full.
- @ref arch_threading. How the wave executor schedules, in depth.
- @ref manual_time. The accumulator, `Time`, and the thread pool.
- @ref tutorial_editor_tool. Build an editor panel that shows `pair_count`
  live.

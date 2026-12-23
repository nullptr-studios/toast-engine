@page scripting_overview_interpreters Interpreters, groups and threads

@tableofcontents

Toast Engine doesn't have a Lua state. It has a pool of them: one per thread that can run scripts, which comes to
`1 + ThreadPool::workerCount()`. Every interpreter gets the same globals. Each node's scripts live on exactly one
interpreter for the node's whole life, and two scripts on two different interpreters can tick at the same time on
two worker threads. That's how a scene with a few thousand scripted nodes uses every core.

@dot
digraph {
  rankdir=TB; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  subgraph cluster_pool { label="LuaState pool (1 + worker count)"; fontname=Helvetica; fontsize=10; style=rounded;
    L0 [label="Interpreter #0"]; L1 [label="Interpreter #1"]; L2 [label="Interpreter #2"]; L3 [label="Interpreter #3"];
  }
  subgraph cluster_a { label="Prefab instance \"Enemy\" (group 7)"; fontname=Helvetica; fontsize=10; style=dashed;
    e1 [label="Enemy"]; e2 [label="Gun"]; e3 [label="Eyes"];
  }
  subgraph cluster_b { label="Prefab instance \"Door\" (group 8)"; fontname=Helvetica; fontsize=10; style=dashed;
    d1 [label="Door"]; d2 [label="Lock"];
  }
  e1 -> L1; e2 -> L1; e3 -> L1;
  d1 -> L2; d2 -> L2;
  p [label="Player\n(no group)"]; p -> L3;
}
@enddot

This has consequences you'll run into on day one.

Globals aren't shared state. A global set in one script exists only on that script's interpreter, where every other
script on the same interpreter can see it and clobber it. No script on another interpreter can. Keep state on
`self` or in file locals and treat globals as off limits.

Calls between nodes cost different amounts. A call into another node's script is immediate when both nodes are on
the same interpreter. When they aren't and the other interpreter is busy, the call waits until the end of the
current wave. @ref scripting_nodes shows what that looks like and how `self:interactsWith(other)` fixes it.

Only plain values cross between interpreters (numbers, strings, vectors, node and asset handles, arrays of those).
A table with keys or a function arrives as `nil`, and a script's `self` arrives as a plain handle to its node. The script
table doesn't travel with it. @ref scripting_nodes_calls has the full
table.

### Where a node lands

You don't pick an interpreter, but the placement isn't random:

| Situation | Interpreter |
|---|---|
| Node inside a prefab instance | The instance's group. Every top-level prefab instance (and each instance nested directly in it) gets its own group, and a group fills one interpreter until 8 of its scripted nodes are there (`LuaState::k_group_chunk`), then moves on to the least loaded interpreter with room |
| Node with no group | The least loaded interpreter. Ties rotate, so equal loads spread out |
| Script loaded by code that's already running on an interpreter | That same interpreter, so the code that created it can talk to it at once |

So an enemy prefab's handful of scripts usually share an interpreter and can call each other freely, while a hundred
enemies spread across all of them.

Here's the placement as a decision, the way `LuaState::assign()` makes it when a prefab is built:

@htmlonly<pre class="mermaid">
flowchart TD
  A["A scripted node is built"] --> F{{"Is code already running<br/>on an interpreter<br/>(a script created it)?"}}
  F -- yes --> F1["Use that interpreter"]
  F -- no --> G{{"Is the node in a<br/>prefab instance group?"}}
  G -- no --> L["Least loaded interpreter<br/>(ties rotate)"]
  G -- yes --> H{{"Does the group already have<br/>an interpreter with fewer than<br/>8 of its nodes?"}}
  H -- yes --> H1["Use the group's interpreter"]
  H -- no --> H2["Least loaded interpreter with room;<br/>it becomes the group's"]
</pre>@endhtmlonly

## The pool at runtime

A pool of interpreters is only half the model. The other half is who's allowed inside each one, and what happens to a
call that can't get in. Every interpreter has a lock. A tick job takes the locks of every interpreter its nodes use
before it starts. Then it runs those nodes one after another and lets go.

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10, style=rounded]; edge [fontname=Helvetica, fontsize=9];
  subgraph cluster_wave { label="One wave of tick"; fontname=Helvetica; fontsize=10; style=dashed;
    J1 [label="Job A\nholds interpreter #1\nEnemy, Gun, Eyes"];
    J2 [label="Job B\nholds interpreter #2\nDoor, Lock"];
    J3 [label="Job C\nholds interpreter #3\nPlayer"];
  }
  W1 [label="Worker 1"]; W2 [label="Worker 2"]; W3 [label="Worker 3"];
  W1 -> J1; W2 -> J2; W3 -> J3;
  Q [label="ScriptDispatch\nqueue", shape=cylinder];
  J3 -> J1 [label="player:hit(enemy)\n#1 is held: queued", style=dashed, color="#9b4fb3"];
  J3 -> Q [style=dashed, color="#9b4fb3"];
  M [label="Main thread\nafter the wave"];
  Q -> M [label="deliver in order\nper interpreter"];
}
@enddot

A call from a running script to another node then takes one of four paths:

@htmlonly<pre class="mermaid">
flowchart TD
  C["Script on interpreter #3 calls<br/>a function on a node whose<br/>scripts live on interpreter #1"] --> S{{"Same interpreter?"}}
  S -- yes --> R1["Plain Lua call, runs now,<br/>arguments passed as they are"]
  S -- no --> O{{"Are older calls to #1<br/>still waiting in the queue?"}}
  O -- yes --> Q["Queue it behind them<br/>(order is kept)"]
  O -- no --> T{{"Try-lock #1"}}
  T -- got it --> R2["Convert the arguments,<br/>run it now on this thread,<br/>unlock"]
  T -- busy --> Q
  Q --> D["Delivered on the main thread after the<br/>current wave (and once at frame start);<br/>dropped if the node died or its script reloaded"]
</pre>@endhtmlonly

Notice what's missing from that chart: waiting. A worker that already holds an interpreter never blocks on another
one. If it did, two workers each holding the interpreter the other wants would wait forever. Only a thread that holds
no interpreter at all is allowed to block. The main thread delivering the queue is one; the editor reading a variable
for the inspector is another.

The practical upshot, for code you write:

| You do this | Same interpreter | Other interpreter, free | Other interpreter, busy |
|---|---|---|---|
| `other:someScriptFunction(x)` | Runs now | Runs now, `x` converted | Queued until after the wave, returns `nil` |
| `other:reflectedCppMethod(x)` | Runs now | Runs now | Runs now: C++ methods don't need the target's interpreter |
| `other.reflected_field` (read or write) | Now | Now | Now; but it's a race if `other` is ticking at the same moment (@ref scripting_lifecycle) |
| `sig:fire(...)` connected to a script function | Runs now | Runs now | Queued |
| `event.send(...)` | Always delivered next frame, on the main thread | | |

That's why `interactsWith` exists: it puts the two nodes in one job, which turns the right-hand column into the
left-hand one for that pair.

\hood
The pool is `scripting::LuaState`. Each `lua_State` stores its pool index in `lua_getextraspace`, so
`LuaState::indexOf()` works on coroutines too. Placement is `LuaState::assign(group, forced)`, and groups come from
`LuaState::newGroup()` in `node_owner.cpp` when a prefab is instantiated.

Locking follows one rule. A thread that owns no interpreter may block in `lock()`. A thread that already owns one
only try-locks others, because two workers each waiting for the other's interpreter would deadlock. A failed
try-lock is what sends a call to `ScriptDispatch`, which drains on the main thread after each wave and once at the
start of the frame (`ScriptDispatch::deliver`, up to 4 rounds per drain).

The tick scheduler keeps every item that needs the same interpreter in one job, so two threads never enter one
interpreter at once. For a scripted node that interpreter is `Node::scriptVm()`. A C++ node that calls Lua functions
a script handed it (a callback, a table of state functions) has no scripts of its own, so it overrides
`Node::luaAffinity()` to name the interpreter those functions live on, and the scheduler runs its tick on the job
that owns that interpreter. The default returns `std::nullopt`, meaning "this node never enters Lua from C++".
@ref arch_threading covers the scheduler end to end.
\endhood

Back to @ref scripting_overview. Next: @ref scripting_overview_autocomplete

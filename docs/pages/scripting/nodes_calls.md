@page scripting_nodes_calls Calling other nodes

@tableofcontents

Calling a function on another node looks like any Lua method call, `door:open()`, but what actually runs, what comes
back and when it runs depend on what `open` is and where the other node's scripts live. This page explains all of
it.

## The two ways to write a call

```lua
door:open(2.0)
door:call("open", 2.0)
```

They're the same call. `call` takes the name as a string, which helps when the name comes from data (a variable, a
signal binding, a table of actions). `self:call(...)` works too.

## What runs

A call by name reaches two kinds of function, in this order:

1. The reflected C++ method of that name, if the node's type has one (`[[Reflect]] void open(f32 speed = 1.0F)`). It
   runs across the whole class chain, every reflected level that declares it, and the most derived level's return
   value is what Lua gets.
2. Every script function of that name on the node, in script order, with the same arguments. That's what lets a
   script extend a C++ method: the C++ part runs, then the script part.

@htmlonly<pre class="mermaid">
flowchart LR
  C["door:open(2.0)"] --> R{{"reflected C++<br/>method 'open'?"}}
  R -- yes --> CPP["run it<br/>(its result goes back to Lua)"]
  CPP --> S{{"scripts define<br/>open()?"}}
  R -- no --> S
  S -- yes --> SC["run open(self, 2.0)<br/>on each script"]
  S -- no --> D["done"]
  SC --> D
</pre>@endhtmlonly

If neither exists, nothing happens and the call returns `nil`. There's no "method not found" error, so a typo fails
silently. Check names with the console's completion (@ref scripting_debugging) when a call seems to do nothing.

### Arguments to a C++ method

Arguments are converted to the C++ parameter types, and a wrong type is an error naming the parameter:

| C++ parameter | Lua argument | Error |
|---|---|---|
| `bool` | boolean | `argument 'x': expected bool` |
| integer | number | `argument 'x': expected int` |
| `f32` / `f64` | number | `argument 'x': expected number (float)` / `(double)` |
| `std::string` | string | `argument 'x': expected string` |
| `glm::vec2/3/4`, `glm::quat` | the matching type | `argument 'x': expected vec3` (and so on) |
| `Box<T>` | a live node handle | `argument 'x': expected Node` / `Node is dead` |
| `Handle<T>` | an asset handle | `argument 'x': expected Asset` |

Parameters with a default value can be left out or passed as `nil`; the C++ default is used. Leaving out one without a
default raises `method 'open': expected at least 1 argument(s), got 0`. Extra arguments are ignored.

## What comes back

Lua gets the C++ method's return value, converted back (numbers, strings, vectors, node and asset handles, arrays).
Script functions' return values are dropped. A function that exists only in another node's script always returns
`nil` to the caller, whatever it returns:

```lua
-- in health.lua on the Player
function M:isDead() return self.health <= 0 end

-- in another node's script
local dead = player:isDead()    -- always nil
```

That's on purpose. As the next section shows, a call into another node's script might not run right away, so there
may be no result to give. Treat script functions on other nodes as commands, not questions. For answers:

| You want | Do this |
|---|---|
| A value the other node has | Make it a reflected C++ field and read it, or have the other script push it to you |
| To know when something happened | Connect to a signal the other script fires (@ref scripting_events) |
| A reply to a request | Pass your node (or its uid) along, and have the other script call you back |
| A global answer | Send an event and listen for the reply event |

Your own script's functions are different. `self:heal(5)` finds `heal` in your table first, so it's an ordinary Lua
call that never leaves the interpreter, and it returns normally.

\note `self:someFunction()` where `someFunction` is defined in *another* script on the same node goes through the node
like any cross-node call: it runs on every script that defines it, and returns `nil`.

## Calls between interpreters

Scripts live on several interpreters (@ref scripting_overview_interpreters), and only one thread can be inside an
interpreter at a time. When your script calls a node whose scripts are on another interpreter, three things can
happen:

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant P as Player script (interpreter #1, worker A)
  participant E as Enemy scripts (interpreter #2)
  participant Q as ScriptDispatch queue
  P->>E: enemy:alert(pos)
  alt same interpreter
    E-->>P: runs now
  else other interpreter is free
    E-->>P: locks it, runs now
  else other interpreter is busy (another worker is in it)
    P->>Q: queue alert(pos)
    Note over P: Player carries on,<br/>the call returns nil
    Q->>E: after the current wave,<br/>on the main thread
  end
</pre>@endhtmlonly

When a call is queued, the log says so once per pair of nodes (for the first 32 pairs):

```
Player (…) called Enemy (…) while its interpreter was busy, so it waits for the end of the wave.
If it has to run at once, declare it with interactsWith()
```

Queued calls run in the order they were made, per interpreter. One that's waiting while newer calls arrive keeps its
place: a call never jumps ahead of an older queued call to the same interpreter. If the target node is destroyed, or
its script is reloaded, before the queue is delivered, the call is dropped.

### Making calls immediate

Tell the scheduler the two nodes talk to each other:

```lua
function M:init()
    local enemy = self:find("Enemy")
    if enemy then self:interactsWith(enemy) end
end
```

From the next frame on, both nodes tick on the same job, so whenever one of them is running, the other's interpreter
is held by the same thread and calls go straight through. The price is that the two don't run in parallel with each
other any more. Declare it for pairs that really chat every frame, not for every node you ever call.

### What survives the trip

Arguments to a call on the same interpreter are passed as they are: tables, functions and your `self` arrive intact.
Across interpreters each argument is converted to a plain value and rebuilt on the other side:

| Value | Across interpreters |
|---|---|
| `nil`, booleans, strings | Unchanged |
| Integers | Integers (32-bit) |
| Floats | Floats |
| `vec2`, `vec3`, `vec4`, `quat`, `color3`, `color4` | Unchanged |
| Node handles | Unchanged (a dead one becomes `nil`) |
| Asset handles | Unchanged |
| Arrays of one of the above | Unchanged |
| Tables with string keys, mixed tables | `nil` |
| Functions | `nil` |
| A script's `self` | A handle to its node (the script table and its variables stay behind) |

Since you don't control which interpreter a node lands on, write calls to other nodes as if they always crossed: plain
values only.

## Call loops

Scripts calling scripts can nest, but only so far. Past `scripting.calls.max_depth` nested calls (default 48, range 8
to 256) the next call is refused with `x() skipped, script calls are nested too deep (call loop?)`. The usual cause is
two nodes calling each other back unconditionally, or a signal connected to a function that fires the same signal.

\hood
The dispatch is `nodeProxyDispatchMethod()` in `node_proxy.cpp`: built-ins first, then
`NodeInfo::callAllDynamic()` for the reflected chain, then `ScriptRuntime::callWithLuaStack()`. When the caller's
interpreter isn't the target's, `callWithLuaStack()` converts the arguments with `luaRefValueToAny()` and goes through
`callWithAnyArgs()`, which tries `lockForCall()`. That refuses while older jobs for the same interpreter are still
queued (to keep the order), and otherwise try-locks. A failure goes to `ScriptDispatch::enqueue()` with a schema version
check, so a call queued against a script that has since reloaded is dropped instead of running against the new one.

From C++, `ScriptRuntime::call(name)` and `callWithAnyArgs(name, args)` follow the same rules, and
`toast::lua::Function::call()` (a captured Lua function) may queue while `callBool()` never does.
\endhood

Back to @ref scripting_nodes. Next: @ref scripting_nodes_assets

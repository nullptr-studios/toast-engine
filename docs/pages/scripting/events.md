@page scripting_events Events and signals from Lua

@tableofcontents

Scripts have two ways to hear about things. Events are global broadcasts: anyone can send a `DamageEvent`, and
everyone who subscribed to `DamageEvent` gets it at the start of the next frame. Signals belong to one node: the door
has an `opened` signal, and only what's connected to that door's `opened` hears it fire, right away.

| | Events | Signals |
|---|---|---|
| Who hears it | Every subscriber to that event type, anywhere | Whatever is connected to that one node's signal |
| When | Queued, delivered at the start of the next frame on the main thread | Immediately, inside `fire()`, on the calling thread |
| Payload | A table with every field of the event struct | Up to four arguments |
| Wired up by | Code (`self.listener:subscribe`) | Code, or the editor's signal panel (saved in the prefab) |
| Can stop the rest | Yes, a handler returns `true` to consume it | No |
| Good for | System news: damage dealt, level loaded, a key pressed | "This node did X": a button was pressed, an enemy died |

A rule of thumb: if the sender knows who should hear it, or a designer should wire it up, it's a signal. If the sender
doesn't know or care who listens, it's an event. @ref manual_events and @ref manual_signals describe both from the
C++ side.

## Events

### Listening

Every node has a `listener`. Subscribe in `init` with the event's descriptor from the `Events` table, and either the
name of one of your script's functions or a function:

```lua
function M:init()
    self.listener:subscribe(Events.WindowFocus, "onFocus")
    self.listener:subscribe(Events.SceneChanged, function(e)
        self._hud = nil   -- look it up again in the new scene
    end)
end

function M:onFocus(e)
    if not e.focused then Time.pause() end
    return false
end
```

The handler gets the event as a fresh table with the event's fields (`e.focused` here). Return `true` to consume it,
so listeners with a lower priority don't see it. Returning nothing is the same as `false`. Lua subscriptions have the
default priority, 0, so a C++ listener with a higher priority sees the event first and can consume it before any
script does.

| Call | What it does |
|---|---|
| `self.listener:subscribe(Events.X, "method")` | Calls `method(self, e)` on this node's scripts when X arrives |
| `self.listener:subscribe(Events.X, fn)` | Calls `fn(e)`. `fn` keeps its upvalues |
| `self.listener:unsubscribe(Events.X)` | Drops every subscription this node's scripts made to X |
| `self.listener:unsubscribe(Events.X, "method")` | Drops only the subscriptions calling `method` |

Things to know about subscribing:

- Subscribing twice subscribes twice: the handler then runs twice per event. `init` runs once per script instance,
  which makes it the safe place.
- A subscription by method name calls that method on every script of the node that defines it, in script order, and
  stops at the first one that returns `true`.
- You don't have to unsubscribe. Subscriptions belong to the node's scripts and disappear when the node is destroyed
  or its scripts reload. After a reload, `init` runs again and subscribes again.
- Errors: subscribing from a node without scripts raises `listener.subscribe: node has no live script runtime`, a bad
  descriptor raises `unknown event descriptor 'X'`, and a callback that's neither a string nor a function raises
  `callback must be a method name or function`.

### What `Events` contains

`Events` has one descriptor per event type registered for Lua: the engine's, plus every event struct in every loaded
extension and game extension. That's where game events come from. A game's C++ code declares

```cpp
struct DamageEvent : public event::Event<DamageEvent> {
	toast::Box<toast::Node> target;
	toast::Box<toast::Node> attacker;
	float amount = 0.0f;
	DamageType type = DamageType::physical;
};
```

and after the next build scripts see `Events.DamageEvent`, with its fields typed in `<namespace>.events.d.lua`.
(That's the real one from our game; its scripts read `event.amount` and `event.attacker:name()`.) The reflection generator picks up any struct deriving from `event::Event<T>` in the extension's scanned headers, nothing else to mark. The engine's own
events and their fields are listed in @ref lua_events.

| Engine events scripts commonly use | Fields |
|---|---|
| `WindowFocus` | `focused` |
| `WindowResize` | `width`, `height` |
| `WindowKey` | `key`, `scancode`, `action`, `mods` (raw; an input extension is nicer) |
| `WindowMouseButton`, `WindowMousePosition`, `WindowMouseScroll` | button/action/mods, x/y, x/y |
| `SceneChanged`, `HierarchyChanged` | none |
| `AssetReloaded` | `uid`, `type`, `replaced` |
| `LoadNodeByURI` (send) | `uri` |
| `ExitApplication` (send) | none; quits the game |

### Sending

```lua
event.send(Events.LoadNodeByURI, { uri = "assets://levels/level_2" })
event.send(Events.ExitApplication, {})
```

The payload is a table with every field of the event, every time. A missing field is an error, not a default (the
message ends in `invalid or missing field 'uri'`). An event with no fields takes an empty table.

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant A as Your script (frame N, any thread)
  participant Q as Event queue
  participant C as C++ listeners
  participant B as Lua listeners
  A->>Q: event.send(Events.X, {...})
  Note over A: send returns at once
  Note over Q: frame N+1 starts:<br/>events are polled on the main thread
  Q->>C: priority > 0 first
  C-->>Q: consumed? stop here
  Q->>B: priority 0, in subscription order
  B-->>Q: return true to consume
</pre>@endhtmlonly

So a script never sees the effect of its own `send` in the same frame. Events sent while the queue is being
delivered go into the next frame, which means two scripts that answer each other's events can't loop within one frame.

Some events are receive-only from Lua: sending one raises `event.send: 'X' is receive-only`. An event is sendable
when every field has a type Lua can build and the struct's constructor takes its fields in order (or it's a plain
aggregate). The engine's world events that carry raw node pointers (`DestroyNode`, `AttachNode`, `CacheNode`,
`MakeNodeGlobal`, `SetWorldRoot`) fail that test.

### How payload fields convert

| C++ field | In Lua |
|---|---|
| `bool`, numbers, `std::string` | `boolean`, number, `string` |
| `glm::vec2/3/4`, `glm::quat` | `vec2/3/4`, `quat` |
| Integer vectors (`glm::ivec3`...) | Float vectors; rounded back when you send |
| `toast::UID` | An 11-character string. Not the same shape as `node:uid()`, which is an integer |
| `toast::Box<Node>` | A node handle. When sending, a handle, a script's `self`, or `nil` |
| `assets::Handle<T>` | An asset handle |
| `std::vector<T>` | A Lua array |
| A nested `[[ToastStruct]]` | A table |

\note Handlers never queue. A method handler whose interpreter can't be locked is skipped with the warning
`Event 'X': its interpreter is busy; the call to 'onX' was skipped`, and a function handler is skipped silently.
Events are delivered on the main thread between frames, so in practice that only happens for events delivered from a
nested dispatch while scripts are running.

## Signals

### Signals that come from C++

A reflected signal on a node shows up as a field. Every node has four, `on_enable`, `on_disable`, `on_begin` and
`on_end`, each passing the node. C++ node types add their own; the physics extension's rigidbodies, for one, have
`contact_begin` and `contact_end`:

```lua
function M:begin()
    local plate = self:find("PressurePlate")
    if plate then
        plate.contact_begin:connect(self, "onStepped")
    end
end

function M:onStepped(other)
    print(other:name() .. " stepped on the plate")
end
```

| Call | What it does |
|---|---|
| `sig:connect(target, "fn")` | Calls `target:fn(...)` with the signal's arguments every time it fires. Returns `false` if the connection couldn't be made |
| `sig:connect(target, "fn", false)` | Same, but calls `fn` with no arguments |
| `sig:disconnect(target, "fn")` | Removes that connection. Returns whether one was removed |
| `sig:clear()` | Removes every connection made from Lua. Connections made in C++ or the editor stay |
| `sig:fire(...)` | Fires the signal from Lua with those arguments |

`target` can be a node handle or a script's `self`. The function is called like any cross-node call
(@ref scripting_nodes_calls): a reflected C++ method of that name runs, then every script function of that name on the
target. Connecting the same target and function twice is refused, so `connect` returns `false` the second time.

A connection to a node that's destroyed is pruned the next time the signal fires. Connections made from Lua aren't
saved anywhere: make them again in `init` or `begin`, which also covers hot reload.

The built-in `on_enable`, `on_disable`, `on_begin` and `on_end` fire once per change, however deep the node's class
chain is, after every C++ level's own function has run and before the node's scripts get the matching callback. So a
handler connected to another node's `on_enable` runs before that node's script `onEnable`.

### Signals a script declares

`Signal.create(...)` makes a signal your script owns. Put it in a field and the engine finds it when the script loads,
the same way it finds variables:

```lua
---@class Crate : Node3D
local M = {}

M.health = 30
M.broken = Signal.create("number")   -- one argument; the type names are labels for the editor

function M:hit(damage)
    self.health = self.health - damage
    if self.health <= 0 then
        self.broken:fire(damage)
    end
end

return M
```

`Signal.create` takes one string per argument the signal carries. The names (`"number"`, `"string"`, `"Node"`, ...)
are shown in the editor and nothing checks them when you fire. For the language server, annotate the field with one of
the typed classes from `signal.d.lua` (`---@type Signal1<number>`) to get argument checking on `fire`.

The signal shows up in the editor's signal panel next to the C++ ones, so a designer can connect `broken` to a function
on another node without touching code. Those editor connections are saved in the prefab and survive hot reload.

@image html scripting_signal_panel.svg "A node with a script: the script's own signal broken() sits on the Lua card (1), and an editor connection (2, green) sends it to the Door's open()"

@htmlonly<pre class="mermaid">
flowchart LR
  subgraph Crate["Crate node"]
    S["crate.lua<br/>M.broken = Signal.create('number')"]
  end
  S -- "editor connection<br/>(saved in prefab)" --> C["Counter:onCrateBroken(damage)"]
  S -- "Lua connection<br/>(made in begin)" --> F["Spawner:spawnLoot()"]
</pre>@endhtmlonly

From code, two rules trip people up.

You can only connect a script signal from the script that owns it. `otherNode.broken` is `nil` in any other script,
because a node handle only exposes reflected members and script functions, never another script's fields. So the
owner does the wiring:

```lua
function M:begin()
    local counter = self:root():find("CrateCounter")
    if counter then self.broken:connect(counter, "onCrateBroken") end
end
```

And the signal only gets its owner when the script finishes loading, so a `connect` at the top level of the file,
before `return M`, fails. Connect in `init` or later.

Arguments go through the same conversion as a call across interpreters: plain values, vectors, colors, nodes, assets
and arrays survive, and a script's `self` arrives as a handle to its node. So `self.broken:fire(self, damage)` is the
way to say "it was me". Tables with string keys and functions arrive as `nil`.

`fire` on a script signal returns nothing. `fire` on a C++ signal returns `true` when it fired and `false` when it
didn't: the source node is dead, the number of arguments doesn't match the signal's, or an argument doesn't convert to
the parameter's C++ type. Nothing is logged in those cases, so when a C++ signal you fire from Lua seems to do
nothing, print what `fire` returned.

### Signals with bound arguments

The editor can connect a signal to a function with different arguments than the signal carries: a literal (`"open"`,
`3`, `true`) or a reordered signal argument. That's set up in the signal panel (@ref editor_manual_workspace), and the
script on the receiving end just sees ordinary arguments.

Next: @ref scripting_vars

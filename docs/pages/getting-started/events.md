@page start_events Events and signals

@tableofcontents

Sooner or later one part of your game has to tell another that something
happened. The coin was picked up, the player died, the window lost focus. You
could find the other node and call a function on it, and sometimes that's the
right answer. But often the sender doesn't know who cares, or the person who
knows is a designer in the editor, not you in the code. Toast Engine has two tools for
that, and they're good at different things.

An **event** is a broadcast. Anyone can send a `PlayerDied`, anyone can listen
for `PlayerDied`, and neither knows about the other. Events are queued and
delivered once a frame, on the main thread.

A **signal** belongs to one node. A door has an `opened` signal; whatever should
react to *that* door opening connects to it; when the door fires it, every
connection runs right there, on the same thread, before `fire()` returns.

| | Event | Signal |
|---|---|---|
| Belongs to | Nobody: it's a type, like `PlayerDied` | One node instance: *this* door's `opened` |
| Who hears it | Everyone subscribed to that type | Whatever is connected to that node's signal |
| When | Queued, delivered at the start of the next frame | Immediately, inside `fire()` |
| Thread | Main thread | Whichever thread fired it (usually a tick worker) |
| Wired up in | Code | Code, or the editor's Signals panel (saved in the scene) |
| Can a listener stop the rest? | Yes, by returning `true` | No |
| Good for | Game-wide news, crossing threads, talking to the editor | "This node did X" wiring between nodes |

The quick test is to ask who the sender is and whether the listener needs to
know. "A door opened" where the listener cares *which* door: signal. "The level
finished loading": event. If a designer should be able to hook it up without
code, it's a signal.

## Events

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant S as Sender (frame N, any thread)
  participant Q as Event queue
  participant L as Listeners (main thread)
  S->>Q: send PlayerDied
  Note over S: send returns at once
  Note over Q: rest of frame N runs without it
  Q->>L: frame N+1, step 2 of the frame:<br/>highest priority first
  L-->>Q: return true to consume (lower priorities don't see it)
  Note over L: then earlyTick, tick ... see the effects
</pre>@endhtmlonly

So a sender never sees the effect of its own event in the same frame, and every
node that ticks in the next frame does. @ref start_frame shows where step 2 is.

### From C++

An event is a struct deriving from `event::Event<Self>`. There's nothing to
register:

```cpp
#include <toast/events/event.hpp>

struct PlayerDied : event::Event<PlayerDied> {
	toast::Box<toast::Node> player;
	i32 score;
	PlayerDied(toast::Box<toast::Node> p, i32 s) : player(p), score(s) { }
};
```

Send it from anywhere, on any thread. The arguments go to the constructor:

```cpp
event::send<PlayerDied>(box(), m_score);    // box(): a Box to this node
```

To listen, a node uses its own listener. Subscriptions made through it are
dropped when the node is destroyed, so you never unsubscribe by hand:

```cpp
void Scoreboard::init() {
	listener().subscribe<PlayerDied>([this](PlayerDied& e) {
		m_best = std::max(m_best, e.score);
	});
}
```

Callbacks run on the main thread, so they can touch any node. A callback may
return `bool`; `true` *consumes* the event and listeners with a lower priority
never see it. Priority is an optional last argument, from -128 to 127, default
0, higher first. Outside a node (in an extension, say), keep an
`event::Listener` as a member and subscribe the same way.

### From Lua

The reflection generator exposes every event struct in the engine and in your
extensions to Lua, as `Events.Name`. Every node has a `listener`:

```lua
function M:init()
    self.listener:subscribe(Events.PlayerDied, "onPlayerDied")
end

function M:onPlayerDied(e)
    print(e.player:name() .. " died with " .. e.score .. " points")
    return false     -- true would consume it
end
```

Subscribe in `init`, which runs once per script. Subscribing twice means the
handler runs twice. Sending takes a table with every field of the event; a
missing field is an error, not a default:

```lua
event.send(Events.LoadNodeByURI, { uri = "assets://levels/level_2.tnode" })
```

Some events can't be sent from Lua. The world events that carry raw node
pointers (`DestroyNode`, `CacheNode` and friends) are receive-only, and trying
raises `event.send: 'X' is receive-only`.

\note A node's listener is muted while its tree is only being edited in the
editor, so your subscriptions start working when you press Play, not when the
level opens.

## Signals

### Declaring one

In C++, a signal is a public member of a node class. Its template arguments are
what it carries, up to four. No attribute is needed; the generator finds it:

```cpp
class [[ToastNode]] GAME_API Health : public toast::Node {
public:
	signals::Signal<i32> damaged;    // amount
	signals::Signal<> died;
	// ...
};
```

A script declares one with `Signal.create`, one string per argument. The strings
are labels for the editor; nothing checks them when you fire:

```lua
M.broken = Signal.create("number")
```

Every node also has four built-in signals that carry the node itself:
`on_enable`, `on_disable`, `on_begin` and `on_end`.

### Connecting and firing

From code you connect a signal to a *function on a node*, by name. That function
can be a `[[Reflect]]` C++ method or a script function; if both exist, both run:

```lua
function M:begin()
    local health = self:find("Health")
    health.died:connect(self, "onDied")    -- calls self:onDied() when it fires
end
```

```cpp
health->died.connect(*spawner, "onEnemyDied");                     // by name
health->damaged.connect(*this, [this](i32 amount) { flash(amount); });   // a lambda, tied to this node
```

Firing is `self.broken:fire(3)` in Lua and `died.fire()` in C++. The node you
connect to is what keeps the connection honest: when it's destroyed, the
connection is skipped and pruned the next time the signal fires.

`self` works anywhere a node is expected, so `sig:connect(self, ...)` and
`sig:fire(self)` both pass your node. Connections made from Lua and C++ aren't
saved. Make them again in `init` or `begin`, which also covers hot reload.

\warning A signal fired from a `tick` runs its connections on that worker
thread, in the middle of the parallel tick. The functions it calls are bound by
the same rules as the tick itself (@ref start_frame): change your own node, not
arbitrary others.

### Wiring in the editor

This is where signals earn their keep. Select a node and open the **Signals**
tab next to the Inspector. It lists the node's signals, C++ and script ones
alike, and what each is connected to.

1. Right-click a signal and choose **Add connection**.
2. Pick the target node, then one of its functions.
3. Drag the signal's arguments onto the function's parameters, or type a
   literal value into a parameter instead.
4. Save the scene.

@image html start_events_signal_panel.svg "Left, the Signals tab on Crate after connecting; right, the Add connection dialog just before Connect. (1) broken, the script signal, under the Lua group. (2) The new editor connection to Counter's onCrateBroken, in green. (3) The function picked on Counter. (4) The number argument dragged onto the damage parameter"

The lines are colored by who made the connection: blue for C++, magenta for
Lua, green for the editor. Only the green ones are saved in the scene, and only
they can be removed in the panel; the others are rebuilt by the code that made
them every time it runs.

## A small example

Two scripts, no extensions needed. A crate takes a point of damage every second
until it breaks, and a counter elsewhere in the level counts broken crates.
Nothing in either script knows about the other: you connect them in the editor.

```lua
-- crate.lua
local M = {}

M.health = 3
M.broken = Signal.create("number")   -- carries the last hit's damage

M._timer = 0
M._done = false

function M:tick()
    if self._done then return end
    self._timer = self._timer + Time.delta()
    if self._timer >= 1 then
        self._timer = 0
        self.health = self.health - 1
        if self.health <= 0 then
            self._done = true
            self.broken:fire(1)
        end
    end
end

return M
```

```lua
-- counter.lua
local M = {}

M._count = 0

function M:onCrateBroken(damage)
    self._count = self._count + 1
    print("crates broken: " .. self._count .. " (last hit: " .. damage .. ")")
end

return M
```

Put `crate.lua` on a node called `Crate` (duplicate it a few times with
**Ctrl+D**, and give each a different **Health**), and `counter.lua` on a node
called `Counter`. On each crate, connect `broken` to `Counter`'s `onCrateBroken`
in the Signals tab, with the `number` argument dropped on `damage`. Play: one
line per crate shows up in the Logs as each one breaks.

Each crate fires from its own `tick`, on a worker thread. If `Counter`'s script
lives on a different Lua interpreter that's busy at that moment, the call waits
until the end of the wave instead of blocking, and the log says so once. That's
harmless here. @ref start_frame explains `interactsWith`, which makes such
calls go through at once.

## Going deeper

- @ref manual_events covers listeners, priorities and consuming, `defer()`,
  listening on your own thread, and events the editor can see.
- @ref manual_signals covers connections, parameter bindings and threads, from C++.
- @ref scripting_events covers both from Lua, with every engine event scripts use.
- @ref editor_manual_workspace covers the Signals panel.

Next: @ref start_assets

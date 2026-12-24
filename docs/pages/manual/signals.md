@page manual_signals Signals and bindings

@tableofcontents

A signal is a list of callbacks that belongs to one node. A door has an `opened` signal; whatever should happen when
*that* door opens connects to it; when the door calls `opened.fire()`, every connection runs, right there, on the
calling thread. No queue, no frame delay, no broadcast to everybody who cares about doors in general.

| | Events | Signals |
|---|---|---|
| Belongs to | nobody: a global broadcast by type | one node instance |
| Runs | next frame, on the main thread | immediately, on the thread that fires |
| Wired in | C++ (`event::Listener`) | C++, Lua, or the editor's signal panel (saved with the prefab) |
| Good for | game-wide news, crossing threads, talking to the editor | "this node did X" wiring between nodes |

The test is usually obvious once you ask who the sender is. "A door opened" where the listener needs to know which
door: signal. "The level finished loading": event.

## Declaring one

Signals are public members of a node class. The template arguments are the values it carries, at most four:

```cpp
#include <toast/world/node.hpp>

class [[ToastNode]] GAME_API Health : public toast::Node {
public:
	signals::Signal<i32> damaged;    // amount
	signals::Signal<> died;

	[[Reflect]] i32 hp = 100;

	void hit(i32 amount) {
		damaged.fire(amount);
		if ((hp -= amount) <= 0) {
			died.fire();
		}
	}
};
```

The reflection generator picks up every member whose type contains `Signal<`, with no attribute needed. That's
what makes the signal show up in the editor's signal panel and in Lua.

Every node also has four built-in signals that carry the node's own Box: `on_enable`, `on_disable`, `on_begin` and
`on_end`. Each fires once, after the matching lifecycle functions of every level of the node's type have run.

## Connecting from C++

There are two ways, and both tie the connection to a node:

```cpp
// a lambda, kept alive as long as *this exists
health->damaged.connect(*this, [this](i32 amount) { flash(amount); });

// a function on a node, by name: a reflected C++ method, a Lua function, or both
health->died.connect(*spawner, "onEnemyDied");
```

The node argument is what keeps the connection honest. Each connection holds a Box to it, and once that node is
destroyed the connection is skipped and pruned the next time the signal fires. You never have to disconnect because
a listener died.

Connecting by name calls `node.call("onEnemyDied", args...)` at fire time, which runs the reflected C++ method if
there is one and the function of that name in every script attached to the node. The signal's arguments are passed
along; pass `forwards_args = false` to call the function with no arguments instead.

Lambda connections have no handle. They're stored under the identifier "Unnamed", so
`signal.disconnect(node, "Unnamed")` removes every lambda connected for that node at once. A named connection is
removed with `disconnect(node, "onEnemyDied")`.

Here's what one `fire()` does:

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant H as health.died.fire()
  participant L as connection list
  participant A as lambda for *this
  participant S as spawner node
  participant Lua as spawner's scripts
  H->>L: take a snapshot (lock held only for the pointer copy)
  loop each connection, in the order they were made
    alt target node destroyed
      Note over H: skip, remember to prune
    else lambda
      H->>A: cb(args...)
    else named, "onEnemyDied"
      H->>S: node.call("onEnemyDied", args...)
      S->>S: C++ method on every type in the chain that has it
      S->>Lua: onEnemyDied in every attached script
    end
  end
  H->>L: prune dead connections (copy, drop, publish)
</pre>@endhtmlonly

Two consequences are worth spelling out. A named connection goes through reflection's call, so it runs the method
on *every* level of the target's type that declares one, root first, and then the scripts (see
@ref manual_reflection). And a slow callback holds up the node that fired, because there's nothing in between:
`fire()` returns when the last connection returns.

The whole C++ surface of a signal:

| Member | Does |
|---|---|
| `connect(node, lambda)` | Lambda tied to `node`'s life. Source `cpp`, identifier "Unnamed". No duplicate check. |
| `connect(node, "name", source, forwards_args, bindings)` | Calls `node.call("name", ...)`. Returns false if the bindings don't fit. No duplicate check. |
| `disconnect(node, "name", source)` | Removes every connection to `node` with that name and source (default `cpp`). |
| `clear(source)` | Removes every connection made by one source. |
| `connections()` | A `signals::ConnectionInfo` per connection: target UID, function, source, forwarding, bindings. Dead targets show until the next fire. |
| `fire(args...)` | Runs them, now, on this thread. |

\note The member `connect()` doesn't check for duplicates; connecting the same function twice calls it twice. The
editor and Lua go through a different path that refuses duplicates.

## From Lua and from the editor

Lua scripts see C++ signals as fields and can make their own:

```lua
function M:begin()
	local health = self:find("Health")
	health.died:connect(self, "onDied")
end

M.exploded = Signal.create("Node", "number")    -- a Lua-declared signal

function M:boom(damage)
	self.exploded:fire(self, damage)
end
```

`clear()` from Lua only removes connections made from Lua. @ref scripting_events has the details.

A signal a script declares with `Signal.create(...)` is a `signals::Signal<signals::DynamicArgs>` underneath: its
arguments are carried as a list of `std::any` and handed straight to the target's scripts. The type names you pass
to `Signal.create` are what the editor panel shows and checks bindings against. Such a signal can be wired in the
editor like a C++ one, and those connections are saved with the prefab too; they're restored once the script has
run and declared the signal.

Firing a C++ signal from Lua converts each Lua value to the exact argument type. A wrong count or a value that won't
convert makes `fire` return `false` without calling anyone, and without raising an error, so check the result
while you're wiring things up.

In the editor, the signal panel on a selected node lists its signals and lets you connect them to functions on other
nodes. Those connections are saved with the prefab and rebuilt when it loads. See @ref editor_manual_workspace.

@image html signals_editor_panel.svg "The Health card in the Signals panel: died() (1) is connected in C++ to the HUD (2, blue) and in the editor to the spawner (3, green)"

### What the panel can connect to

When you pick a target node, the panel asks the engine which of its functions the signal could call
(`RequestSignalCallables`), and grays out the ones that won't work, with the reason on hover. The rules: a reflected
C++ method has to return `void`, no parameter may be a container, and a connection identical to one that already
exists is refused. Functions defined only in a script on the target are offered too, and a function that exists in
both C++ and a script gets both calls, as described above. If the function takes parameters, forwarding the
signal's arguments is on by default; switch it off, or bind parameters, when they don't line up.

The panel talks to the engine entirely through events, so you can drive it from your own tools:

| Event | Direction | Carries |
|---|---|---|
| `RequestSignalState` / `SignalState` | editor asks, engine answers | Every signal of a node with its connections and argument types. |
| `RequestSignalCallables` / `SignalCallables` | editor asks, engine answers | Candidate functions on a target, with `compatible` and `disabled_reason`. |
| `AddSignalConnection` | editor to engine | Makes an `editor` connection, bindings included. |
| `RemoveSignalConnection`, `ClearEditorSignalConnections` | editor to engine | Remove one, or all on one signal. Only `editor` connections are touched. |

Signals are identified by the declaring class *and* the name, so a subclass can declare a signal with the same name
as one in its base and the panel still tells them apart.

### How connections are saved

An `editor` connection is a `@signal` line in the source node's chunk of the `.tnode` file: the target's UID, the
function in quotes, and, if there are bindings, an encoded binding string:

```
died @signal = Kx9mN2pQ4rS "onEnemyDied"
damaged @signal = Kx9mN2pQ4rS "playSound" "l3:hitl3:0.5"
```

In the binding string, `s<n>;` means "signal argument n" and `l<length>:<text>` is a literal, so the second line
binds `playSound("hit", "0.5")`. A line with several connections wraps at 90 columns with backslash continuations.

When the prefab loads, connections are restored after every node in the file exists, so the target is always looked
up in the *same file*. Three things can go wrong, and none of them stops the load:

| Log line | Cause |
|---|---|
| `Prefab signal '<name>' on '<node>' references missing UID <uid>` | The target node was deleted. That connection is dropped. |
| `Prefab signal '<name>' on '<node>' could not connect to '<function>'` | The target's function changed and the saved bindings don't fit any more. |
| `Prefab signal '<name>' is not available on node '<node>'` | The node's type, and its scripts, no longer have a signal by that name. |

The third case keeps the connections dormant on the node, and they're written back on save. So renaming a signal in
C++ doesn't silently delete the wiring from every scene; rename it back, or rewire it in the panel, and save.

Each connection remembers who made it: `cpp`, `lua` or `editor`. Only `editor` connections are written into the
prefab. Code and script connections are rebuilt by the code that made them, every time it runs. That split is also
why `clear(signals::ConnectionSource::editor)` wipes what the panel made and leaves code and scripts alone.

## Parameter bindings

Sometimes the function you want to call doesn't match the signal. `damaged(i32 amount)` should call
`playSound(std::string clip, f32 volume)`. Bindings fill each parameter of the target from either a signal argument
(by index) or a literal written as text:

```cpp
using signals::ParamBinding;
health->damaged.connect(*speaker, "playSound", signals::ConnectionSource::cpp, true, {
    {.kind = ParamBinding::Kind::literal, .literal = "hit"},
    {.kind = ParamBinding::Kind::literal, .literal = "0.5"},
});
```

This is what the editor's signal panel builds when you bind parameters there, and it's the main reason bindings
exist. The binding list is checked against the target's real signature when the connection is made: the count has
to match the parameter count, every index has to be in range, and every literal has to parse. Otherwise `connect()`
returns `false` and nothing is connected.

Literals are parsed once, at connect time:

| Parameter type | Literal text |
|---|---|
| `bool` | `true`, `false`, `1`, `0` |
| integers, `f32`, `f64` | a number |
| `std::string` | the text as is |
| `glm::vec2`/`vec3`/`vec4` | numbers separated by spaces, like `0 1 0` |
| untyped Lua parameter | a prefix picks the type: `i:3`, `n:0.5`, `s:hit`, `b:true` |

Containers can't be bound. A signal argument bound to a parameter of another arithmetic type is converted with a
`static_cast`, so an `i32` amount can feed an `f32` volume.

## Threads

fire() runs every connection on the thread that called it. A signal fired from a node's `tick()` runs its callbacks
on a wave worker, in the middle of the parallel tick, so they're bound by the same rules as the tick itself: touch
your own node and the nodes you depend on, not arbitrary others. @ref manual_ticking explains those rules. If a
callback has to do something that needs the main thread, it can hand the work to toast::defer().

\hood
The connection list is copy-on-write: a `std::shared_ptr<const std::vector<Connection>>` behind a mutex. connect()
and disconnect() copy the list, change the copy and publish it; fire() takes a snapshot and walks it with no lock
held. So connecting from one thread while another fires is safe, and a callback can connect or disconnect during a
fire (the change applies from the next one). Copying a Signal shares the current list, and the next connect on
either copy splits them. Dead connections are pruned at the end of fire().
\endhood

Next: @ref manual_nodes

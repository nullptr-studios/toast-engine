@page manual_events Events

@tableofcontents

An event is a struct that anyone can send and anyone can listen to. The sender doesn't know who's listening, the
listeners don't know who sent it, and nothing runs at the moment of sending: the event is queued, and the main
thread delivers the whole queue once per frame. That makes events the right tool for news that several systems care
about ("the window resized", "the player died", "an asset was replaced") and for anything that starts on another
thread.

For "this particular node did something, tell the nodes wired to it", use a signal instead. @ref manual_signals
compares the two.

The moving parts, all of which this page goes through:

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  senders [label="event::send<T>(...)\nany thread"];
  q [label="queue\n(two buffers, one pool,\nall types in send order)", shape=cylinder];
  poll [label="event::pollEvents()\nmain thread, top of frame"];
  info [label="subscriber list for T\npriority 127 ... -128"];
  l1 [label="Listener callbacks\n(main thread)"];
  tl [label="ThreadListener's hidden\ncallback (priority 0)"];
  tq [label="private queue"];
  tcb [label="your thread's\npollEvents()"];
  proto [label="TOAST_PROTO_EVENT\nserialiser"]; cs [label="C# editor"];
  lua [label="Lua listeners"];
  senders -> q; q -> poll; poll -> info;
  info -> l1; info -> tl; info -> proto; info -> lua;
  tl -> tq [label="copy"]; tq -> tcb;
  proto -> cs [label="protobuf bytes"];
  cs -> q [label="events_send()"];
}
@enddot

## Defining and sending

An event type derives from `event::Event<Self>`:

```cpp
#include <toast/events/event.hpp>

struct PlayerDied : event::Event<PlayerDied> {
	toast::UID player;
	i32 score;
	PlayerDied(toast::UID p, i32 s) : player(p), score(s) { }
};
```

The base's constructor is private and befriends `Self`, so the classic copy-paste slip `struct A : Event<B>`
doesn't compile. There's nothing to register.

Send it from anywhere, any thread:

```cpp
event::send<PlayerDied>(uid(), m_score);
```

The arguments are forwarded to the constructor, and the event is built in place in a pooled buffer under a mutex.
It's cheap, but if building the event itself is expensive (formatting a long string, copying a big array), check
`event::hasSubscribers<PlayerDied>()` first and skip it when nobody listens. It counts every subscription. ThreadListeners count, and
so do listeners that are switched off, so a `false` really means nobody could hear it.

## Listening

event::Listener owns subscriptions and removes all of them when it's destroyed. Keep one as a member of whatever
should react:

```cpp
#include <toast/events/listener.hpp>

class Scoreboard : public toast::Node {
	event::Listener m_events;

public:
	void begin() {
		m_events.subscribe<PlayerDied>([this](PlayerDied& e) {
			m_deaths.push_back({e.player, e.score});
		});
	}
};
```

A callback can take the event or nothing, and return `bool` or `void`: `bool(T&)`, `void(T&)`, `bool()` and
`void()` all work. Callbacks run on the main thread, inside event::pollEvents(), so they can touch the world.

A Listener can't be copied or moved (its callbacks hold a pointer to its enabled flag), so it lives where it's
declared. `m_events.enabled(false)` switches all of its callbacks off without unsubscribing; a disabled callback
behaves as if it returned `false`. Destroying a Listener from inside one of its own callbacks is safe.

To remove one subscription and keep the others, give it a label and unsubscribe by label:

```cpp
m_events.subscribe<PlayerDied>("hud", [this] { flashSkull(); });
m_events.unsubscribe<PlayerDied>("hud");
```

Labels don't have to be unique; unsubscribing removes every subscription to that type with that label.

## Priorities and consuming

Every subscription has a priority, an `i8` from -128 to 127, default 0. Higher runs first; equal priorities run in
the order they subscribed. A callback that returns `true` consumes the event, and lower priorities never see it.

```cpp
// a pause menu that swallows key presses while it's open
m_events.subscribe<event::WindowKey>([this](event::WindowKey&) { return m_open; }, 50);
```

The priority goes after the callback (or after the label and the callback). Use consuming sparingly: it's the one
thing about events that creates hidden coupling, because a listener at priority 50 silently decides what a listener
at 0 gets.

## When delivery happens

The engine calls event::pollEvents() once per frame, right after the window has pumped its OS events and before the
extensions' `earlyTick()` and the node ticks. So an event sent during frame N is handled at the top of frame N+1,
and every system that ticks in N+1 sees its effects.

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant W as Worker thread
  participant Q as Event queue
  participant M as Main thread
  W->>Q: send PlayerDied (frame N)
  Note over M: frame N ticks without it
  M->>Q: pollEvents (top of frame N+1)
  Q->>M: priority 50 callback
  Q->>M: priority 0 callback, unless consumed
  Note over M: earlyTick, node ticks...
</pre>\endhtmlonly

The queue is double-buffered. pollEvents() swaps buffers first, so an event sent from inside a callback goes into
the other buffer and arrives next frame. A callback that re-sends the event it's handling can't loop forever.

Across types, events are delivered in the order they were sent. All types share one queue, so if a worker sends
`LoadNode` and then `toast::defer(...)`, the load request is handled before the deferred function runs. Within one
event, the callbacks run from priority 127 down to -128 and stop at the first one that returns `true`:

@htmlonly<pre class="mermaid">
flowchart LR
  E["PlayerDied from the queue"] --> A["priority 50<br/>pause menu"]
  A -->|"returned false"| B["priority 0<br/>scoreboard"]
  A -->|"returned true"| X["consumed: nobody else sees it"]
  B -->|"returned false"| C["priority 0, subscribed later<br/>ThreadListener copy"]
  C --> D["priority -10<br/>analytics"]
  D --> F["event destroyed,<br/>memory back to the pool"]
</pre>@endhtmlonly

The event object only lives for its own dispatch. Don't keep a pointer or reference to it, or to anything inside it,
past the callback; copy what you need.

\hood
Event types are keyed by `typeid(T).name()` in a process-wide registry that's leaked on purpose, not by the address
of a template static. That's what lets two DLLs that include the same header share one subscriber list, even though
each has its own instantiation of `Event<T>`. It's also why an extension built with a different compiler couldn't share
events; the ABI tag check refuses such a library before it gets that far.

Dispatch walks a snapshot of the callback list without holding the lock. One consequence: if you unsubscribe a
callback while that same event type is being dispatched, it can still run once for the event currently being
delivered. Callbacks and their captures are freed after the dispatch finishes, so it never runs on freed memory.

A nested pollEvents() (the extension manager calls it during long builds so progress reaches the editor) doesn't
swap buffers; it drains what's been sent since the outer call started.
\endhood

Two settings help when dispatch gets slow. `events.dispatch.slow_warning` (milliseconds, 0 by default, which means
off) warns when one event's callbacks take longer than that. `events.dispatch.log` logs every event's type and time
and is meant for short debugging sessions. The lines look like `struct PlayerDied took 2.41 ms to dispatch` and `struct PlayerDied took 0.012 ms`; the
name is the compiler's type name, which is why MSVC puts `struct` in front.

## Getting back to the main thread

toast::defer() runs a function on the main thread at the next dispatch. It's just an event carrying a
`std::function`, with all the rules above:

```cpp
#include <toast/events/defer.hpp>

toast::ThreadPool::pushRaw([uid] {
	auto mesh = buildMesh(uid);        // worker thread
	toast::defer([uid, mesh] {
		applyMesh(uid, mesh);          // main thread, next frame
	});
});
```

It's also the way to postpone something that can't happen mid-tick, like removing a node while the tree is being
walked.

## Listening on your own thread

A render, audio or network thread that wants events without locking against the main thread uses
event::ThreadListener. You subscribe the same way, but your callbacks run when *your* thread calls
`pollEvents()` on the listener:

```cpp
class AudioThread {
	event::ThreadListener m_events;

	void run() {
		m_events.subscribe<PlaySound>([this](PlaySound& e) { start(e.clip); });
		while (m_running) {
			m_events.pollEvents();    // PlaySound callbacks run here
			mix();
		}
	}
};
```

Behind it, one hidden main-thread callback per event type copies each event into a private queue. So the event must
be copy constructible, and the hidden callback sits at priority 0 and never consumes. A main-thread listener with a
higher priority that consumes the event stops it before the copy happens.

\note A ThreadListener's own methods aren't locked against each other. Call `subscribe`, `unsubscribe`, `clear` and
`pollEvents` all from the thread that owns it.

## Events from Lua

Scripts use the same bus. The reflection generator finds every struct deriving `event::Event<Self>` in the headers
it scans (yours included) and registers it as `Events.<Name>`. No marker is needed:

```lua
function M:init()
    self.listener:subscribe(Events.PlayerDied, "onPlayerDied")
end

function M:onPlayerDied(e)
    toast.info("respawn in " .. e.respawn_delay)
    return false    -- true consumes it, same as in C++
end

event.send(Events.PlayerDied, { player = self, respawn_delay = 5.0 })
```

An event is subscribable from Lua when all its fields have types Lua understands, and sendable when, on top of
that, it has a constructor taking those fields in order (or is an aggregate). Lua subscriptions belong to the node's
scripts and go away with them. @ref scripting_events has the details, from which field types convert to how this
fits with signals.

## The engine's own events

These are the events the engine itself sends or listens to. Extensions add their own (input actions, physics contacts);
their pages list them.

| Event | Direction | What it's for |
|---|---|---|
| `ExitApplication` | send it | Asks the app to quit at the end of the frame. |
| `WindowClose` | engine sends | The close button was clicked. |
| `WindowResize`, `WindowDisplayScale`, `WindowFocus`, `WindowHdr` | engine sends | Window state changed. See @ref manual_window. |
| `WindowKey`, `WindowChar`, `WindowMouseButton`, `WindowMousePosition`, `WindowMouseScroll`, `WindowDrop` | engine sends | Raw input from the window. |
| `WindowMouseLock` | send it | Locks or frees the mouse for mouse-look. |
| `DebugOverlayCursor`, `DebugOverlayCapture` | debug overlay sends | The overlay wants the cursor, or is eating input. |
| `LoadNode`, `LoadNodeByURI` | send it | Load a prefab as a new tree. |
| `SetWorldRoot`, `CacheNode`, `DestroyNode`, `MakeNodeGlobal`, `AttachNode` | send it | Move trees around the World. See @ref manual_world. |
| `SceneChanged`, `HierarchyChanged` | engine sends | The scene root was replaced; nodes were added under a live tree. |
| `ReloadAssetsManifest`, `ClearUnusedAssets` | send it | Re-read the asset database; free unused assets now. |
| `AssetReloaded`, `AssetReplaced`, `ScriptAssetReloaded`, `PrefabAssetReloaded` | engine sends | Hot reload results. See @ref manual_assets. |
| `PreviewAsset` | editor sends | Unsaved asset contents to preview. |
| `ExtensionReloadProgress`, `ExtensionsChanged`, `ExtensionUpdateAvailable`, `MissingNodeTypes`, `StartupProgress` | engine sends | Extension builds and loads. See @ref manual_extensions. |
| `RequestSignalState`, `SignalState`, `AddSignalConnection`, ... | editor and engine | The editor's signal panel. See @ref manual_signals. |

Everything is in the `event` namespace. `toast::defer()` rides on one more, `toast::_detail::Defer`, which you never
use by name.

## Events the editor can see

The editor is a C# program. It can't see C++ types, so it talks to the engine with events serialized as protobuf
messages. Any event can join in: describe it as a `.proto` message, specialize event::ProtoTraits to convert both
ways, and put `TOAST_PROTO_EVENT` in a `.cpp`.

```cpp
// game_events.proto:  package game;  message ScoreChanged { int32 score = 1; }
#include "game_events.pb.h"
#include <toast/events/proto_event.hpp>

template<>
struct event::ProtoTraits<ScoreChanged> {
	using Proto = game::ScoreChanged;
	using Event = ScoreChanged;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_score(e.score);
		return p;
	}

	static auto fromProto(const Proto& p) -> Event { return Event {p.score()}; }
};

TOAST_PROTO_EVENT(ScoreChanged);
```

The event is now known to the C API in `ffi/events.h` by its full message name, `game.ScoreChanged`.
`events_send()` parses bytes into a C++ event and queues it like any other send; `events_listener_subscribe()`
attaches a callback that receives every such event serialized. On the C# side `editor.Engine.Events.Send()` and
`editor.Engine.Listener` wrap these with the classes `protoc` generates from the same file:

```csharp
editor.Engine.Events.Send(new ScoreChanged { Score = 10 });

var listener = new editor.Engine.Listener();
listener.Subscribe<ScoreChanged>(e => Log.Info($"score {e.Score}"));            // on the engine's tick thread
listener.SubscribeOnUiThread<ScoreChanged>(e => ScoreText = e.Score.ToString()); // on Avalonia's UI thread
```

Registrations belong to the module that made them and disappear when it unloads. Use one `TOAST_PROTO_EVENT` per
line: the macro builds its variable name from `__LINE__`, so two on the same line collide.

To build `.proto` files in an extension, add the `protobuf.cpp` rule and the cached `protobuf-cpp` package, the way
toast-editor's own `xmake.lua` does. @ref arch_events covers the bus and the C API round trip in depth, and
@ref scripting_events covers events from Lua.

Next: @ref manual_signals

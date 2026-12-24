@page arch_events The event bus and proto events, in depth

@tableofcontents

An event in Toast Engine is any C++ struct that derives from `event::Event<Self>`. You send one from any thread, it waits in
a queue, and at the start of the next frame the main thread hands it to every subscriber, highest priority first,
until one of them says it's handled. The same queue carries the editor's messages: a C# protobuf message is parsed
into the matching C++ event and joins the queue like any other.

@ref manual_events shows how to use all of this. This page is about how it's built: the type registry, the two
queue buffers, why unsubscribing during a dispatch is safe, and how the protobuf bridge works. The code is in
`engine/src/toast/events/`.

## One registry, shared by every library

Event types aren't registered anywhere by hand. The first time any code touches `Event<T>`, `_detail::eventInfo()`
looks up `typeid(T).name()` in a process-wide map and creates an `EventInfo` if there isn't one. That map lives in the
engine DLL and is leaked on purpose, so other statics can still use it while modules unload at exit.

Keying by type name is what makes cross-library events work. The engine, the editor extension and three extensions all
compile their own copy of `Event<WindowResize>`, but they all ask for the same name and get the same `EventInfo`,
so an extension can subscribe to an event only the engine sends. Each library caches the reference in a function-local
static inside `Event<T>::info()`, which means the map is searched once per type per library.

An `EventInfo` holds a `std::multimap<i8, Callback, std::greater<>>` of subscribers, so higher priorities come first
and equal priorities keep subscription order, plus a flat `processing` vector used during dispatch and a mutex.

@dot
digraph {
  rankdir=LR;
  node [shape=box, fontname=Helvetica, fontsize=10, style=rounded];
  edge [fontname=Helvetica, fontsize=9];
  subgraph cluster_libs {
    label="each library's own copy of Event<T>::info()"; fontname=Helvetica; fontsize=10; style=dashed;
    eng [label="toast_engine\nstatic EventInfo&"];
    ed [label="editor extension\nstatic EventInfo&"];
    plug [label="an extension\nstatic EventInfo&"];
  }
  map [label="process-wide map in toast_engine\nkey: typeid(T).name()\n(leaked on purpose)", shape=cylinder];
  info [label="EventInfo for T\nmultimap<i8, Callback, greater>\nprocessing vector, cached flag\nmutex"];
  eng -> map; ed -> map; plug -> map;
  map -> info [label="one per type name"];
}
@enddot

## Sending: two pools and a bump allocator

`event::send<T>(args...)` takes `queue_mutex`, allocates `sizeof(T)` from the active pool and placement-news the
event there. There are two pools. Each is a 4 KiB inline buffer behind a `std::pmr::monotonic_buffer_resource`, which
falls back to the heap when a frame sends more than that, plus a vector of event pointers in send order. Allocation is
a pointer bump, and freeing a whole frame's events is one `release()`.

`send` is thread-safe and cheap, but it isn't free: it takes a mutex. If building an event is expensive, check
`event::hasSubscribers<T>()` first.

## Dispatch

`event::pollEvents()` runs on the main thread, once per frame, right after the window's own events are turned into
engine events.

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant Any as Any thread
  participant Q as Pools [A] [B]
  participant Main as pollEvents (main)
  participant Subs as Subscribers of T
  Any->>Q: send#lt;T#gt;() into A
  Main->>Main: flushDeferred()
  Main->>Q: swap: send() now writes into B
  loop each event in A, in send order
    Main->>Subs: notify() by priority
    Subs-->>Main: true = consumed, stop
    Subs->>Q: anything they send goes into B
    Main->>Main: destroy_at(event)
  end
  Main->>Q: clear A, release its memory
</pre>\endhtmlonly

The swap is what keeps dispatch finite. An event sent from inside a callback goes into the other pool and is
delivered next frame, so a subscriber that answers `Ping` with `Ping` can't loop forever inside one poll. The walk
re-reads the vector's size under the lock on every step, because another thread may still be appending to a pool
that's receiving (and the vector can reallocate while it does).

Nested polls exist. During a long extension build the extension manager calls `pollEvents()` from inside its progress
callback so the editor's progress bar keeps moving. A nested call doesn't swap; it drains the pool that's currently
receiving, which holds whatever the outer dispatch's callbacks have sent so far. Only the outermost call and the first
nested level reset their pool afterwards.

`_detail::dispatchPending()` polls up to four times, until both pools are empty, then flushes deferred deletes. The
engine uses it at shutdown and before an extension unloads, so no queued event outlives the library that defines its
type.

## Calling subscribers without holding a lock

`Event<T>::notify()` takes the type's mutex only long enough to check a `cached` flag. If anyone subscribed or
unsubscribed since the last dispatch, it rebuilds `processing` from the multimap. Then it releases the lock and walks
`processing`. A callback that returns `true` consumes the event and the walk stops.

Walking without the lock is what lets callbacks subscribe and unsubscribe freely, but it has a consequence: a callback
removed during a dispatch is still in `processing`, so it can run once more for the event being delivered. Its memory
is still valid because of deferred deletion.

When a callback is unsubscribed, `_detail::deferDelete()` frees its storage immediately if no dispatch is running
anywhere. If one is, the free is queued and happens at the start of the next outermost `pollEvents()`, before any
callback runs. The one exception is a module unload: inside an `UnloadScope` deletes are always immediate, because the
code that would run the destructor is about to be unmapped.

`event::Listener` builds on that. It's an RAII owner of subscriptions and unsubscribes everything in its destructor.
Its enabled flag is a heap-allocated atomic that's also freed through `deferDelete`, so a callback already in flight
never reads freed memory. It isn't copyable or movable; keep it as a member.

## Events on your own thread

`event::ThreadListener` is for a worker that wants events delivered on its own thread, an audio thread for example.
For each event type it registers one hidden receiver with the global list at priority 0. The receiver copies the event
into a mutex-protected queue and never consumes it. The owning thread calls `ThreadListener::pollEvents()` to run its
callbacks.

Two things follow from that design. A main-thread subscriber with a priority above 0 that consumes the event stops it
before the copy is made, so the worker never sees it. And `subscribe`, `unsubscribe`, `clear` and `pollEvents` aren't
synchronized against each other; call them all from the owning thread.

## Finding slow subscribers

Two settings in the `events` group help when a frame stalls in dispatch:

| Key | Default | Effect |
|---|---|---|
| `events.dispatch.slow_warning` | 0 (off) | Warns "`<type>` took N ms to dispatch" when one event's subscribers take longer than this many ms |
| `events.dispatch.log` | false | Logs the time of every event dispatched. Noisy; for debugging only |

With both off, dispatch doesn't even read the clock.

## The protobuf bridge

The editor is written in C#, so it can't send a C++ struct. It sends a protobuf message instead, and the engine needs
to know which C++ event that message becomes. An event opts in by specializing `event::ProtoTraits<T>` and adding one
line in a .cpp file:

@code{.cpp}
template<>
struct event::ProtoTraits<event::ScoreChanged> {
	using Proto = proto::events::ScoreChanged;
	using Event = event::ScoreChanged;
	static auto toProto(const Event& e) -> Proto { Proto p; p.set_score(e.score); return p; }
	static auto fromProto(const Proto& p) -> Event { return Event {p.score()}; }
};
TOAST_PROTO_EVENT(ScoreChanged);
@endcode

`TOAST_PROTO_EVENT` defines a static `ProtoAutoRegister<T>` whose constructor runs while the library loads. It
registers three function pointers (send, subscribe, unsubscribe) under the message's full protobuf name, for example
`proto.events.ScoreChanged`, tagged with `currentModule()`. The library load runs inside the extension's
`ModuleScope`, so the tag is right, and the `proto events` unload step (order 100) erases the entry when the module
unloads.

The variable name is built from `__LINE__`, so two `TOAST_PROTO_EVENT` uses on one line collide. One per line.

### A round trip

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant UI as C# (UI thread)
  participant CAPI as events_* (engine)
  participant Q as Event queue
  participant Tick as Tick thread
  participant Cpp as C++ subscriber
  UI->>CAPI: events_send("proto.events.PingRequest", bytes)
  CAPI->>CAPI: Proto::ParseFromArray, fromProto()
  CAPI->>Q: event::send#lt;PingRequest#gt;()
  CAPI-->>UI: 0 (or -1 unknown name, -2 bad bytes)
  Tick->>Q: pollEvents() at the next toast_tick()
  Q->>Cpp: PingRequest
  Cpp->>Q: event::send#lt;PingReply#gt;()
  Tick->>Q: pollEvents() one frame later
  Q->>CAPI: PingReply to the C# subscription's lambda
  CAPI->>CAPI: toProto(), SerializeAsString()
  CAPI->>UI: callback(name, bytes, user_data) on the tick thread
  Note over UI: Listener.SubscribeOnUiThread posts<br/>the handler to the dispatcher
</pre>\endhtmlonly

`events_send` returns as soon as the event is queued. Nothing happens until the tick thread's next poll, and a reply
sent by a C++ subscriber is delivered a frame after that, because it was sent during a dispatch.

On the receiving side, `events_listener_create()` returns a handle to an ordinary `event::Listener` owned by the C API.
`events_listener_subscribe(handle, name, callback, user_data, priority)` subscribes a lambda that converts the event
with `toProto()`, serializes it and calls the C function pointer. A nonzero return from the callback consumes the
event, and the priority is the same `i8` as everywhere else, so a C# subscriber can sit above or below C++ ones.
Exceptions thrown while serializing are caught and logged ("Failed to serialize event ..."), so one bad event doesn't
stop the rest of the chain.

The C# side is `editor.Engine.Events` and `editor.Engine.Listener` in toast-editor. The engine is given one
`UnmanagedCallersOnly` function and a subscription id as `user_data`; the managed code looks the handler up by id.
@ref arch_ffi covers the rest of that boundary.

### Rough edges

`events_listener_unsubscribe(handle, name)` removes every subscription to that name on the handle, not just one. The
C# `Listener` keeps one subscription per type, so it never notices.

A C# subscription to an event a *extension* registers survives that extension's reload. The C++ half of a subscription, the
lambda and its destructor, is built from the extension's registry entry, so it's compiled into the extension's library and
can't outlive it. The C API keeps its own record of every subscription instead: the listener handle, the full
protobuf name and the caller's callback, which lives in the caller's code and is safe. At step 100 of the extension's
unload it removes the C++ halves while the library is still loaded, and keeps the records. When the reloaded extension
registers the event again, every record for that name is subscribed afresh, to the new library's code.

The editor's `Listener` objects therefore don't need to know a reload happened. Between the unload and the reload the
event doesn't exist, so nothing arrives, and sending it from C# in that window is a no-op. If the new build renamed or
removed the event, the records wait, harmlessly, until it comes back or the listener is destroyed.

## Lua

Lua sees events through generated bindings: every event struct the reflection generator finds gets
`registerLuaEvent<T>` in the module's `reflect.generated.cpp`, and an entry in `events.d.lua`. Lua callbacks are
ordinary subscribers on the main thread, with one difference: they never queue. If the target script's interpreter is
busy, the callback is skipped (method subscriptions log a warning). See @ref scripting_events.

## Where to start reading the code

| To understand | Open |
|---|---|
| The registry, the two pools, `pollEvents()`, deferred deletes | `engine/src/toast/events/event.cpp`, `event_internal.hpp` |
| `Event<T>::info()`, `notify()`, `send<T>()` | `engine/src/toast/events/event.hpp`, `event.inl` |
| `Listener` | `engine/src/toast/events/listener.cpp`, `listener.inl` |
| `ThreadListener` | `engine/src/toast/events/thread_listener.cpp`, `thread_listener.inl` |
| The slow-dispatch settings | `engine/src/toast/events/event_params.hpp` |
| `ProtoTraits`, `TOAST_PROTO_EVENT`, `events_*` | `engine/src/toast/events/proto_event.hpp`, `proto_event.cpp`, `engine/src/toast/ffi/events.h` |
| Where the frame polls | `Engine::tick()` in `engine/src/toast/engine.cpp` |
| The C# side | `toast-editor/app/Engine/Events.cs`, `Listener.cs` |
| Lua event registration | `engine/src/toast/scripting/lua_event.cpp` |

Next: @ref arch_assets

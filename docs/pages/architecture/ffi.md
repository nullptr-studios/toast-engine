@page arch_ffi The C API and how the editor talks to the engine

@tableofcontents

The engine is C++, and both programs that run it are C#. C# can call C functions directly (P/Invoke), but not C++
ones: no classes, no templates, no exceptions, no name mangling. So the engine exports a flat C API, and everything
the editor or the player does to the engine goes through it, or through one of two other doors described below.

This page lists those doors, the rules every function on them follows, which thread each call lands on, and walks
through real round trips from a click in the editor to the engine and back. The headers are in
`engine/src/toast/ffi/`; the C# side is `player/src/toast_engine.cs` and `toast-editor/app/Engine/`.

## Three doors

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  cs [label="C# host\n(editor or player)"];
  subgraph cluster_engine { label="toast_engine.dll"; fontname=Helvetica; fontsize=10; style=rounded;
    capi [label="toast_* functions\nengine.h, settings.h, log.h"];
    ev [label="events_* functions\nevents.h"];
    bus [label="event queue"];
  }
  subgraph cluster_ext { label="an extension's DLL"; fontname=Helvetica; fontsize=10; style=rounded;
    exp [label="extern \"C\" exports\n(TOAST_EXTENSION_EXPORT)"];
  }
  cs -> capi [label="1. lifecycle, assets,\nextensions, settings, logs"];
  cs -> ev [label="2. protobuf messages"];
  ev -> bus;
  cs -> exp [label="3. GetModuleHandle +\nGetProcAddress"];
}
@enddot

1. **The engine's C API.** About seventy `toast_*` functions across `engine.h`, `settings.h` and `log.h`: the
   lifecycle, asset tools, extension management, settings and logging. Every host uses these.
2. **Proto events.** `events_send` and `events_listener_*` put protobuf-encoded events on the engine's event bus and
   take them off again. The editor uses this for almost everything that isn't a one-off call: selection, the
   inspector, the hierarchy, history, toolbar state. @ref arch_events explains the bridge.
3. **Extension exports.** Any extension can export its own `extern "C"` functions, and the editor looks them up by
   library name. The editor extension uses this for workspaces and viewport frames; an editor extension uses it to reach
   its own native code.

Choose by shape. A call that needs an answer right now (create a workspace, give me the frame) is an export or a C API
function. A notification, or anything the engine should react to during its frame, is an event.

## Rules for the whole engine C API

These hold for every function in `engine.h`, and mostly for the others:

| Rule | Detail |
|---|---|
| One engine | `toast_create()` returns an `engine_t*`, but only `toast_destroy()` takes it. Everything else works on the single instance and does nothing if there isn't one |
| Strings in | UTF-8, null where the comment allows it |
| Results | `int` results are 1 for success and 0 for failure (the event and settings functions differ, see below) |
| Strings out | JSON and names returned as `const char*` live in a `thread_local std::string`. They stay valid until the same thread calls another such function, so copy them at once |
| Exceptions | Nothing throws across the boundary. Every function is `noexcept` in C++ (`NOEXCEPT` in the header) |
| Export macro | `TOAST_C_API`: `dllexport` when building the engine, `dllimport` for C or C++ users, default visibility elsewhere |

The return conventions do differ between headers, which is worth a table of its own:

| Header | Success | Failure |
|---|---|---|
| `engine.h` | 1 | 0 |
| `events.h` `events_send` | 0 | -1 unknown event name, -2 the bytes didn't parse |
| `events.h` `events_listener_subscribe` | 0 | -1 unknown listener or name |
| `settings.h` `toast_settings_set_text` | 1 | 0, with the reason in `toast_settings_last_error()` |
| editor `toast_viewport_get_frame` | 1 copied | 0 no new frame, -1 buffer null or too small |

Here's what one ordinary call looks like from both sides. The Extensions page of the editor's Project settings asks for the extension list:

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant UI as UI thread (C#)
  participant T as Tick thread (C#)
  participant R as DllImport resolver
  participant E as toast_engine (C++)
  UI->>T: ToastEngine.OnTickThread(() => toast_extensions_json())
  Note over UI: blocks until the tick thread runs it
  T->>R: first call only: "toast_engine"
  R-->>T: NativeLibrary.Load(EngineDllPath())
  T->>E: toast_extensions_json()  [noexcept]
  E->>E: build JSON from ExtensionManager::list()
  E->>E: g_ffi_string = json.dump()  (thread_local)
  E-->>T: const char* into g_ffi_string
  T->>T: Marshal.PtrToStringUTF8: copied into a managed string
  T-->>UI: string
  UI->>UI: JsonDocument.Parse, build ExtensionInfo list
</pre>\endhtmlonly

The copy on the tick thread is the part that matters. The pointer is only good until that thread makes another call
that returns a string, and the tick thread makes plenty of them.

## engine.h, grouped

| Group | Functions |
|---|---|
| Before init | `toast_create`, `toast_set_working_directory`, `toast_set_network`, `toast_set_run_mode`, `toast_set_load_mode`, `toast_open_asset_database`, `toast_mount_pack` |
| Lifecycle | `toast_init`, `toast_create_window`, `toast_start_game`, `toast_start_scene`, `toast_tick`, `toast_should_close`, `toast_request_close`, `toast_max_tick_rate`, `toast_shutdown`, `toast_destroy` |
| Project | `toast_reload_manifest`, `toast_reload_project_settings`, `toast_console_is_open` |
| Extensions | `toast_extensions_json`, `_plan`, `_add_host`, `_add`, `_remove`, `_set_enabled`, `_recompile`, `_set_override`, `_check_updates`, `_update`, `_skip_update` |
| Asset tools | `toast_asset_create`, `toast_asset_thumbnail`, `toast_asset_import`, `toast_asset_types_json` |

The header has a complete C host loop in its file comment, and it's short enough to quote:

@code{.c}
engine_t* engine = toast_create();
toast_set_working_directory(project, artwork, cache, saved, core);
toast_set_run_mode(1);
toast_init();
toast_create_window("");
toast_start_game();
while (!toast_should_close()) {
    toast_tick();
    // sleep to respect toast_max_tick_rate()
}
toast_shutdown();
toast_destroy(engine);
@endcode

Order matters at the start. Working directory, network, run mode, load mode and (for a packed game) the asset database
must all be set before `toast_init()`, because init opens the project, reads settings and loads extensions using
them. @ref arch_run_modes shows what the player passes in each mode.

`settings.h` enumerates and edits every registered parameter (`toast_settings_count`, `_get_desc`, typed getters and
setters, `_get_text`/`_set_text`, `_reset`, `_save`, `_restore`, `_cook` and so on). Setters queue the change and wait
up to 250 ms for the main thread to apply it, so the editor reads back its own write. `log.h` has `toast_trace` to
`toast_critical`, which the editor's C# logger calls with the caller's file and line. Unlike `TOAST_CRITICAL` in C++,
`toast_critical` doesn't abort.

## Which thread a call runs on

There's no locking around the engine's state for C callers. The rule is simple: call the engine from the thread that
calls `toast_tick()`, and only from there. The exceptions are the functions that only queue something:
`events_send`, the settings setters (they queue and wait), and the editor's `toast_viewport_*` exports, which go
straight to a renderer that has to be thread-safe for exactly this reason.

The player is single-threaded, so it never thinks about this. The editor isn't. Its UI runs on Avalonia's UI thread,
and the engine ticks on a background thread started in the `ToastEngine` constructor:

@code{.cs}
// app/Engine/ToastEngine.cs, the tick loop, trimmed
while (!token.IsCancellationRequested && toast_should_close() != 1) {
    DrainTickQueue();   // UI work runs between two frames, never inside one
    toast_tick();
    PaceTick(stopwatch, ref nextTick, token);   // sleep to toast_max_tick_rate(), spin the last ms
}
@endcode

UI code that needs the engine calls `ToastEngine.OnTickThread(work)`. It queues the work, blocks until the tick thread
has run it right before the next `toast_tick()`, and returns the result or rethrows the exception. If the caller is
already on the tick thread, or the loop isn't running, it runs the work inline. If the engine shuts down first, the
caller gets an `OperationCanceledException` instead of waiting forever. Every `ExtensionCommands.*` call and
`IEditorHost.OnTickThread` go through it.

\warning Don't call `OnTickThread` from the UI thread while the tick thread is itself waiting on the UI thread (inside
a `Dispatcher.UIThread.Invoke` from an event handler, for example). Each waits for the other.

## Round trip: opening a scene

Double-clicking a `.tnode` in the asset browser ends in a direct export call, followed by events for everything the
panels show.

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant UI as UI thread (C#)
  participant Tick as Tick thread (C#)
  participant Ed as Editor extension (C++)
  participant Bus as Event queue
  UI->>Tick: OnTickThread(open workspace), blocks
  Tick->>Tick: DrainTickQueue() before toast_tick()
  Tick->>Ed: toast_open_workspace(uid)
  Ed->>Ed: assets::load#lt;Prefab#gt;, new Workspace,<br/>owners::add under the editor's ModuleScope
  Ed-->>Tick: workspace_result {uid, name}
  Tick-->>UI: handle, unblocks
  UI->>Bus: Events.Send(SetActiveWorkspace{handle})
  UI->>Bus: Events.Send(RequestHierarchyUpdate)
  Tick->>Bus: next toast_tick(): pollEvents()
  Bus->>Ed: RequestHierarchyUpdate (active workspace answers)
  Ed->>Bus: send UpdateHierarchyData
  Tick->>Bus: one frame later
  Bus->>UI: UpdateHierarchyData via SubscribeOnUiThread
</pre>\endhtmlonly

`workspace_result` is a plain struct, `{u64 uid; const char* name}`, and `name` points into a `thread_local` string
in the editor extension. The C# side copies it before doing anything else.

## Round trip: a value typed in the inspector

The inspector never calls C++ functions. It sends `NodeChangeParam` with the node's UID (0 for the focused node), the
field name and the value as text. On the next tick the handler of the active workspace (the event has no handle, so
every other workspace ignores it) parses the text into the field's
type, applies it (to the whole multi-selection, except transforms and scripts), records an undo step, and sends
`WorkspaceHistoryCommitted`. At 12 Hz the workspace also sends `InspectorContent` with every field as text, which is
how the panel learns the value actually stored, clamped or rejected. Events carry no reply address. The C# side
matches answers by workspace handle and, where it matters, a request id (saves use one).

## Calling an extension's own exports

An extension declares an export with `TOAST_EXTENSION_EXPORT`:

@code{.cpp}
extern "C" TOAST_EXTENSION_EXPORT auto my_ext_voxel_count() noexcept -> u32 {
	return g_world ? g_world->count() : 0;
}
@endcode

From an editor extension, `IEditorHost.Export<TDelegate>("my_ext_voxel_count")` binds it from the extension's own extension
by default. Under the hood (`Ext.Get` in `app/Engine/ExtensionFfi.cs`, and `NativeExports.Find` in
`app/Extensions/EditorExtensionManager.cs`) the extension id becomes a library name by
replacing `.` and `-` with `_`, and the module is found with `GetModuleHandleW(name + ".dll")` on Windows or
`NativeLibrary.TryLoad("lib" + name + ".so")` on Linux. Nothing is loaded that the engine didn't load.

Because the engine loads a fresh shadow copy on every hot reload, the module handle changes and any function pointer
you kept now points into an unloaded library. `Ext.Get` caches the delegate keyed by (extension, function, delegate
type) and remembers the module handle it came from, so asking again after a reload gets the new one. Ask every time
rather than storing the delegate yourself.

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant C as C# caller
  participant X as Ext.Get
  participant OS as GetModuleHandleW / NativeLibrary
  participant D as com_me_voxels.dll (current copy)
  C->>X: Get#lt;IntVoid#gt;("com.me.voxels", "my_ext_voxel_count")
  X->>OS: GetModuleHandleW("com_me_voxels.dll")
  OS-->>X: handle H1 (0 if not loaded: return null)
  alt cache has this key with module H1
    X-->>C: cached delegate
  else first call, or a reload changed the handle
    X->>OS: NativeLibrary.TryGetExport(H1, name)
    X->>X: GetDelegateForFunctionPointer, cache (H1, delegate)
    X-->>C: delegate
  end
  C->>D: delegate() on the tick thread
  Note over D: after a hot reload the handle is H2,<br/>the cache entry no longer matches and is replaced
</pre>\endhtmlonly Call it on
the tick thread like any engine function, unless you wrote it to be thread-safe.

\note On Linux, `NativeLibrary.TryLoad` on an already loaded library bumps its reference count, which `GetModuleHandleW`
doesn't do on Windows. Nobody has hit a problem from it yet.

## Exposing a new engine function

When the engine itself needs a new entry point, add it to the right header in `engine/src/toast/ffi/` with
`TOAST_C_API` and `NOEXCEPT`, implement it next to the others (most live at the bottom of `engine.cpp`) with a
`try`/`catch` around anything that can throw, and add the `[LibraryImport("toast_engine")]` declaration on the C#
side. Keep the types C-shaped: integers, `const char*` UTF-8, pointers to plain structs whose layout C# declares the
same way. Return JSON in the thread-local buffer when the answer is structured.

## Where to start reading the code

| To understand | Open |
|---|---|
| Every engine C function and its doc comment | `engine/src/toast/ffi/engine.h`, `settings.h`, `log.h`, `events.h`, `export.h` |
| Their implementations, `g_ffi_string` | the bottom of `engine/src/toast/engine.cpp` |
| `events_send`, `events_listener_*` | `engine/src/toast/events/proto_event.cpp` |
| The player's bindings, a minimal host | `player/src/toast_engine.cs`, `player/src/program.cs` |
| The editor's bindings, the DLL resolver, the tick loop, `OnTickThread` | `toast-editor/app/Engine/ToastEngine.cs` |
| Extension exports from C# | `toast-editor/app/Engine/ExtensionFfi.cs` (`Ext`), `NativeExports` in `app/Extensions/EditorExtensionManager.cs` |
| `TOAST_EXTENSION_EXPORT` | `engine/src/toast/extensions/extension.hpp` |
| The editor extension's exports (workspaces, viewport) | `toast-editor/src/editor/editor_extension.cpp` |

Next: @ref arch_editor

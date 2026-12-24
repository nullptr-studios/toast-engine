@page arch_editor How the editor is put together

@tableofcontents

Toast Editor is two programs' worth of code in one process. The window, the panels, the asset browser, everything else you
click: all of it is a C# Avalonia app. The scenes you edit live in the engine, which the app loads as a native library, and the
editing logic that needs to touch nodes (selection, gizmos, undo snapshots, play mode) is a C++ engine extension that
ships with the editor. The viewport picture comes from whatever renderer extension the project uses.

This page shows how those pieces find each other, which thread runs what, how a frame gets from the renderer to the
screen, and what happens when any of them is reloaded. The C# app is `toast-editor/app/`, the native extension is
`toast-editor/src/editor/`. @ref editor_manual describes the editor from the user's side, and @ref editor_extensions_cpp
and @ref editor_manual_extensions are the APIs for extending it.

@image html arch_editor_layers.svg "Who draws what: Avalonia panels (1), the viewport image from the renderer extension (2), and the gizmo and selection outline, drawn by the editor extension through debug draw (3)"

## The pieces

@dot
digraph {
  rankdir=TB; compound=true; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  subgraph cluster_cs { label="editor.exe (C#, Avalonia)"; fontname=Helvetica; fontsize=10; style=rounded;
    ui [label="Panels, asset browser,\nhistory graph, git, logs"];
    te [label="ToastEngine\n(tick thread, OnTickThread)"];
    vc [label="ViewportControl\nSharedViewportPresenter"];
    pm [label="EditorExtensionManager\n(collectible load contexts)"];
  }
  subgraph cluster_native { label="native, loaded by the engine"; fontname=Helvetica; fontsize=10; style=rounded;
    engine [label="toast_engine"];
    edext [label="editor extension\n(editor.toast, src/editor)"];
    rend [label="renderer extension"];
    other [label="other extensions"];
  }
  plugcs [label="C# editor extensions\n(<extension>/editor/*.csproj)"];
  te -> engine [label="toast_* , events_*"];
  ui -> te [label="OnTickThread,\nEvents.Send"];
  te -> edext [label="toast_*_workspace exports"];
  vc -> edext [label="toast_viewport_* exports\n(compositor threads)"];
  edext -> rend [label="services: editor.viewport", style=dashed];
  rend -> edext [label="services: editor.workspace_host", style=dashed, dir=back];
  other -> edext [label="editor.workspace_host", style=dashed, dir=back];
  pm -> plugcs [label="dotnet build, load"];
  engine -> edext [label="loads"]; engine -> rend [label="loads"]; engine -> other [label="loads"];
}
@enddot

The editor extension isn't listed in your project. The app passes its own folder to `toast_extensions_add_host()`
before init, along with every folder in the `TOAST_EDITOR_EXTENSIONS` environment variable (separated by `;` on
Windows), and the extension manager treats those like project extensions. That's how every project gets the editor's
native half without depending on it.

The editor runs with run mode 0 (`RunMode::editor`), network allowed, and never calls `toast_create_window()`. There's
no SDL window. Every `toast::window` function returns its "no window" value, and a renderer that wants to appear in the
editor has to notice that and provide a viewport instead (below).

## Startup, in order

`LaunchProject` builds a `ToastEngine`, and its constructor blocks for the whole engine init:

1. Prepare the log server next to the SDK (a symlink, or a copy where symlinks fail).
2. `NativeLibrary.Load` the engine DLL, then `toast_create()`.
3. `toast_set_working_directory(project, artwork, .toast/cache, save data, <sdk>/assets)`,
   `toast_set_run_mode(0)`, `toast_set_network(1)`.
4. `toast_extensions_add_host()` for the editor's folder and `TOAST_EDITOR_EXTENSIONS`.
5. `ExtensionEvents.StartEarly()`. The listener for extension build progress has to exist before init, because init
   is where extensions build.
6. `toast_init()`. Extensions are resolved, built if needed, activated; the World is created; `load()` runs.
7. Write the Lua stubs (`toast_generate_data_schema_stubs`, `toast_generate_asset_type_stubs`), sync `.d.lua` files
   into `.toast/lua`, read the reflection JSON, refresh the core mounts.
8. Create the main window, start the tick thread, start the full extension listener, then refresh the C# editor
   extensions. An update check for extensions runs on the thread pool.

## Threads

| Thread | What runs there |
|---|---|
| UI thread | Avalonia, all view models, the asset database (`AssetStore`), git, imports |
| Tick thread | `toast_tick()` and everything inside it; work queued with `OnTickThread`; `Listener.Subscribe` handlers |
| Compositor / render threads | `toast_viewport_*` calls from the viewport control |
| Thread pool | Extension builds (`dotnet build`), thumbnails, update checks |

The tick thread is the engine's main thread. @ref arch_ffi explains `OnTickThread` and why the UI never calls the
engine directly. The practical rule for C# code: subscribe with `SubscribeOnUiThread` if the handler touches a
control.

The tick thread paces itself with `toast_max_tick_rate()` (`project.max_tick_rate`, 500 by default), sleeping until
1 ms before the deadline and spinning the rest, because Windows sleeps are too coarse for a 144 Hz deadline.

## The editor extension

`editor::EditorExtension` (`editor_extension.cpp`) is an ordinary extension with `TOAST_EXTENSION`. It does four jobs.

### It owns the workspaces

Every open scene or prefab tab is a `toast::Workspace`, a node owner registered with `toast::owners` beside the World.
The extension keeps a map from workspace handle to owner UID (guarded by a mutex) and always looks owners up through
`owners::find()`, so a removed owner simply comes back null. `add()` registers each workspace inside
`ModuleScope(m_module)`, so the owners belong to the editor's module and are destroyed at unload step 1 if the editor
extension ever unloads without cleaning up.

An *editing* workspace runs `load`, `init` and `begin` once and then only editor ticks: `editorTick` on nodes that
have it, extension preview tickers, the editor camera, extension tools, the transform update, enabled-state deltas for the
hierarchy, the ruler, and the inspector, which sends `InspectorContent` and `InspectorLuaContent` at most 12 times a
second for the active, focused workspace. It never runs gameplay ticks.

A *play* workspace (`PlayWorkspace`, made by `toast_play_workspace`) is a clone of the source tree that does run them,
started either as Play or as Simulate, which nodes can tell apart with `playMode()` (@ref arch_run_modes),
with its own scheduler, only while it's the active tab. While one exists, editing workspaces stop receiving world
events (`receivesEvents()`), and edits made during play go to the clone and are thrown away on stop.

\htmlonly<pre class="mermaid">
stateDiagram-v2
  direction LR
  [*] --> Editing: toast_open_workspace / toast_create_workspace
  Editing --> Editing: NodeChangeParam, gizmo drags...<br/>(each one an undo snapshot)
  Editing --> Playing: Play (F5) or Simulate (Shift+F5),<br/>toast_play_workspace clones the tree
  Playing --> Paused: WorkspacePause{paused=true}
  Paused --> Playing: WorkspacePause{paused=false}
  Playing --> Editing: Stop, WorkspaceDestroy(play handle)
  Paused --> Editing: Stop
  Editing --> [*]: tab closed, WorkspaceDestroy
</pre>\endhtmlonly

Only one workspace is *active* at a time (`Workspace::activeHandle()`, set by `SetActiveWorkspace`). Editing events
without an explicit handle are handled by the active workspace and ignored by the rest; events that carry a handle
(saves, autosaves, history, ruler commands) reach background tabs too.

Undo isn't implemented in C++. The revision graph lives in C#, and the native side only takes whole-tree binary
snapshots before and after each edit, applies a snapshot on undo, and runs three-way merges for cherry-pick. Every edit
serializes the scene twice, which you notice on very large scenes. Restoring a snapshot rebuilds the whole tree, so a
`Box` held across an undo goes stale; tools should look nodes up by UID.

### It provides the workspace host

`editor::IWorkspaceHost` is provided as the service `editor.workspace_host`. Other extensions use it to register
viewport tools, preview tickers, play hooks and the ruler's snap step. The host can disappear and come back with a new
`instance()` whenever the editor extension reloads, which is why @ref editor_extensions_cpp tells extensions to check it
every tick.

### It drives the renderer's viewport

Every engine tick, `EditorExtension::tick()` calls `syncViewport()`, which pushes the active workspace's state into the
`editor::IViewport` service (`editor.viewport`) if a renderer provides one:

1. If the viewport object changed since last tick (a renderer loaded or reloaded), resend the View-mode list.
2. `setDebugDrawEnabled(true)`, `setOwner(active workspace)`, so the renderer draws only that tree.
3. Show Others: when it's on for this workspace, find the level and the instance being edited, and call
   `setSecondaryOwner(level, root * inverse(instance), instance)` so the level is drawn around the prefab with the
   instance itself hidden.
4. While not playing, draw the gizmo with debug lines and collect the selection's outline ids.
5. Feed extension gizmos the pointer (`IGizmos::setPointer`) and add their outlines.
6. `setOutlined(ids)` and `setGameView(playing with the game camera)`.

The editor camera isn't pushed here; each workspace calls `setCameraOverride(&camera)` from its own tick, and the
renderer copies it.

When no workspace is open at all, the extension ticks a `FlyCamera` instead, using raw delta time so it moves while
paused. That's for a game running in its own window with the renderer setting `renderer.editor_camera` on: it reads
the window's keys and mouse, turns them into the same camera events the viewport sends, and flies a free camera.

### It exports C functions for the app

| Export | Called from | Does |
|---|---|---|
| `toast_create_workspace(type)` | tick thread | New unsaved scene with a root of `type` |
| `toast_open_workspace(uid)` | tick thread | Opens an asset; the handle is the asset's UID; fails if already open |
| `toast_open_workspace_from(uid, uri)` | tick thread | Opens from another text `.tnode`, for autosave recovery |
| `toast_play_workspace(source, simulate)` | tick thread | Clones a workspace into a play workspace, in `PlayMode::play` or, with `simulate` nonzero, `PlayMode::simulate` |
| `toast_rename_prefab_root(path, name)` | tick thread | Rewrites the root name in a file, text or binary |
| `toast_create_tnode(path, type)` | tick thread | Writes a new prefab file |
| `toast_bake_asset(uid, out)` | build | Writes a prefab in `SaveMode::game` binary for baking |
| `toast_generate_data_schema_stubs(path)` | startup | LuaLS classes for every data schema |
| `toast_generate_asset_type_stubs(path)` | startup | LuaLS classes for every asset type |
| `toast_viewport_*` | compositor threads | Plain forwards to `IViewport`; 0 (or -1) without one |
| `toast_viewport_available()` | UI | Whether any renderer provides a viewport |

## Frame transport

The renderer draws on the tick thread like it always does, into its own images. Getting those pixels on screen
involves three threads that never wait for each other:

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant UI as UI thread
  participant T as Tick thread
  participant EE as EditorExtension::tick
  participant R as Renderer (IViewport)
  participant C as Compositor / animation frame
  UI->>T: Events.Send(WindowResize, mouse, camera...)
  T->>T: toast_tick(): pollEvents()
  T->>EE: tick
  EE->>R: setOwner, setOutlined, setGameView,<br/>gizmo lines through debug draw
  T->>R: renderer's own tick: draw into slot k or the CPU buffer
  C->>R: toast_viewport_* : newest ready frame
  R-->>C: slot k (shared) or bytes (readback)
  C->>C: present
</pre>\endhtmlonly The viewport control has to get
those pixels into an Avalonia window. There are two ways, and the control picks the fast one when it can.

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  r [label="renderer\n(IViewport)"];
  ring [label="ring of exportable images\n(slots, one generation per size)"];
  rb [label="CPU copy\n(row_pitch >= width * 4)"];
  comp [label="Avalonia compositor\n(imported GPU texture)"];
  bmp [label="WriteableBitmap\n(Bgra8888)"];
  r -> ring [label="shared path"];
  ring -> comp [label="hold, present, release"];
  r -> rb [label="readback path"];
  rb -> bmp [label="getFrame() when frame_id changes"];
}
@enddot

**Shared frames** are zero-copy. `toast_viewport_enable_shared(adapter_luid, device_uuid)` asks the renderer to share
images with the GPU Avalonia composites on; it returns false when the adapters differ or the platform isn't supported.
The renderer keeps a small ring of exportable images, called slots, and starts a new *generation* of them whenever the
size or device changes. On Windows the slots are D3D11 shared textures synchronized with a keyed mutex; on Linux they
are Vulkan memory file descriptors with a ready and a done semaphore per slot.

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant VC as ViewportControl (animation frame)
  participant SP as SharedViewportPresenter
  participant Ed as toast_viewport_* (editor ext)
  participant R as Renderer
  VC->>SP: frame callback
  SP->>Ed: get_shared_frame()
  Ed->>R: getSharedFrame(out)
  R-->>SP: {size, frame_id, generation, slot, slot_count}
  alt new generation
    loop each slot
      SP->>Ed: export_shared_slot(generation, i)
      Ed->>R: exportSharedSlot -> OS handles
    end
    SP->>SP: import into the compositor
  end
  SP->>Ed: hold_shared_slot(generation, slot, frame_id)
  Ed->>R: holdSharedSlot (false if no longer the newest)
  SP->>SP: present the slot's image
  SP->>Ed: release_shared_slot(generation, slot, consumed=1)
</pre>\endhtmlonly

A frame already shown (same generation and `frame_id`) isn't presented again. Holding a slot keeps the renderer from
drawing into it while the compositor reads it; the renderer refuses the hold if that slot is no longer the newest
ready one. Any failure (no GPU interop, a different adapter, a device loss, an import error) logs one warning and the
control falls back for good.

**Readback** always works. On each animation frame the control calls `toast_viewport_get_frame(dst, capacity,
&frame)`, which returns 1 with a fresh frame, 0 when there's nothing new, and -1 (still filling `frame`) when the
buffer is null or too small, so the app can size its buffer. Frames are copied into a `WriteableBitmap` only when
`frame_id` changes. It costs a GPU-to-CPU copy per frame.

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant VC as ViewportControl (animation frame)
  participant Ed as toast_viewport_get_frame
  participant R as Renderer
  participant T as Tick thread
  T->>R: draw frame N, copy it to a CPU buffer<br/>(every frame while sharing is off)
  VC->>Ed: get_frame(null, 0)
  Ed->>R: getFrame
  R-->>VC: -1, {width, height, row_pitch, frame_id = N}
  alt frame_id unchanged
    VC->>VC: nothing to do
  else new frame
    VC->>VC: (re)allocate WriteableBitmap if the size changed
    VC->>Ed: get_frame(bitmap address, row_bytes * height)
    Ed->>R: getFrame: memcpy the newest frame
    R-->>VC: 1
    VC->>VC: InvalidateVisual()
  end
</pre>\endhtmlonly

The size doesn't go through `toast_viewport_resize`. The control sends a `WindowResize` event whenever its pixel size
changes (and `WindowDisplayScale` when the scaling does), the same events a game window produces, and the renderer
resizes from those. `toast_viewport_request_readback()` isn't part of the live loop either. It asks for one CPU copy
even while the shared path is on, which is what node thumbnails use. A renderer has to read back every frame by itself
while sharing is off, the way mafia-voxels does.

\note `editor/viewport.hpp` describes the readback path as "the app calls requestReadback(), then polls getFrame()".
The viewport control doesn't do that today, so a renderer that waits for the request before reading back shows a
frozen picture on the readback path.

Readback is used when a graphics debugger is attached (RenderDoc, PIX or Nsight don't like shared resources), when
`TOAST_VIEWPORT_READBACK=1` is set, and after the shared path fails. `toast_viewport_set_window_state(focused,
minimized)` lets the renderer throttle while the editor is in the background.

The struct layouts (`ViewportFrame`, `ViewportSharedFrame`, `ViewportSharedHandles`) are read by C# by field order.
Don't reorder their fields.

@image html arch_editor_no_renderer.svg "The viewport of a project without a renderer"

If no extension provides `IViewport`, the viewport shows an overlay saying the project has no renderer, or one that
doesn't implement an editor viewport. Everything else in the editor still works.

## Input

Input goes the other way as engine events. The viewport control converts Avalonia input into the same proto events a
game window produces: `WindowMousePosition` (pixels from the top-left), `WindowMouseButton`, `WindowMouseScroll`,
`WindowKey` (SDL keycodes), `WindowChar`, plus `WindowResize` and `WindowDisplayScale`. Holding the right mouse button
switches to the editor camera's events instead (`EditorCameraFlyMode`, `EditorCameraMoveState`, `EditorCameraLook`,
`EditorCameraGesture`). In play mode a click hands input to the game, and the backtick key takes it back. C# viewport
tools from editor extensions see pointer and key events before any of this is sent.

On the C++ side a mouse press goes to the ruler, then extension tools, then extension gizmos, then the built-in gizmo, and
only then counts as a click that picks a node (press and release within 4 px).

## C# editor extensions

Any loaded, enabled extension with an `editor/*.csproj` next to its manifest gets a C# extension. `EditorExtensionManager`
builds it with `dotnet build` on the thread pool, output in `.toast/cache/editor_extensions/<id>/<gen>/`, and loads the
assembly into a collectible `AssemblyLoadContext` so it can be unloaded and replaced. Assemblies the editor already has
(its own `editor.dll`, Avalonia, Protobuf) resolve to the host's copies, which is what lets extension code use editor
types. A file watcher rebuilds on `.cs`, `.axaml` or `.csproj` changes after 600 ms of quiet. A failed build keeps the
old extension loaded. Its state is on the extension's card in Project settings > Extensions, on the "Editor tools" row of the
expanded card: how many tools it registered, "Building", or "Failed" and the first line of the build output that
contains "error". The whole output goes to the log. @ref editor_manual_extensions has the API.

@image html arch_editor_extensions_tab.svg "Project settings > Extensions with two cards expanded. (1) Mafia Voxels' editor extension built and registered two tools. (2) The Palettes extension failed to build, so the row shows Failed and the first error line, cut off at the window edge; the log has the whole build output. (3) Palettes builds from a local folder; this button goes back to the repository"

## When the native side reloads

The editor extension can be hot-reloaded like any other. Its `beforeReload()` writes every *editing* workspace into
the extension's reload stash and then removes all workspace owners. Per workspace it stores the handle, the editor
camera's `View` struct as raw bytes, a binary editor snapshot of the tree, the root name and the source path. A play
session is not stashed; it ends. `afterReload()` rebuilds each workspace from the stash, restores its camera and the
active handle. Because the camera is copied raw, changing `EditorCameraController::View`'s layout breaks the restore
for that one reload.

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant EM as ExtensionManager::recompile
  participant EE as old editor extension
  participant St as reload stash ("workspaces")
  participant NE as new editor extension
  participant CS as C# app
  EM->>EE: beforeReload()
  EE->>St: per editing workspace: handle, camera View bytes,<br/>binary editor snapshot, root name, source path
  EE->>EE: end play sessions, remove every workspace owner
  EM->>EM: deactivate, rebuild, activate
  EM->>NE: afterReload()
  NE->>St: takeStash("workspaces")
  NE->>NE: rebuild each workspace under its old handle,<br/>restore camera, restore the active handle
  EM-->>CS: ExtensionsChanged
  CS->>CS: re-read reflection
  CS->>NE: RequestHierarchyUpdate, SetFocusedNode
</pre>\endhtmlonly

Combined with the engine's own World stash (@ref arch_modules), this means no node in any owner survives a reload as
an object, which is what lets the unload steps free asset and node types safely. Everything the C# side holds is
handles and UIDs, so the panels just ask again. A rebuilt workspace starts with nothing focused, so the hierarchy sends
its selection once more and the Inspector rebuilds its cards from the new reflection. The extension also sends
`RequestHierarchyUpdate` after script and asset reloads, and the app re-pushes toolbar state when focus returns.

## Where to start reading the code

| To understand | Open |
|---|---|
| Startup, the tick thread, `OnTickThread`, pacing | `toast-editor/app/Engine/ToastEngine.cs` |
| The editor extension: workspaces, `syncViewport()`, exports, reload stash | `toast-editor/src/editor/editor_extension.cpp` |
| An editing workspace's tick, inspector, undo snapshots | `toast-editor/src/editor/workspace.cpp`, `workspace_history.cpp` |
| Play mode | `toast-editor/src/editor/play_workspace.cpp` |
| The host service extensions use | `toast-editor/src/editor/workspace_host.cpp`, `workspace_host.hpp` |
| The renderer contract | `toast-editor/src/editor/viewport.hpp` (`editor::IViewport`) |
| The viewport control: readback, input, resize | `toast-editor/app/Workspace/ViewportControl.axaml.cs` |
| The shared path | `toast-editor/app/Workspace/SharedViewportPresenter.cs` |
| Extension exports from C# | `toast-editor/app/Engine/ExtensionFfi.cs` |
| C# editor extensions | `toast-editor/app/Extensions/EditorExtensionManager.cs` |
| A real `IViewport` | `src/renderer/editor_viewport.cpp` and `src/renderer/output/shared_texture_output_target.cpp` in mafia-voxels |

Next: @ref arch_run_modes

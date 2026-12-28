@page editor_extensions_cpp The editor's C++ SDK

@tableofcontents

The C# side of an editor extension draws panels. Anything that has to happen *inside
the engine* while you edit (handling clicks in the viewport, previewing animations
without pressing Play, recording undo steps for your own edits, providing the
viewport's picture) is done in C++ from your extension, against the editor's C++
SDK. This page is that SDK.

It's four headers in the editor SDK's `include/editor/` folder, all header-only,
with nothing to link:

| Header | Gives you |
|---|---|
| `editor/workspace_host.hpp` | `IWorkspaceHost`, `IWorkspace`, `IWorkspaceTool`, `HistoryEntry`: the open scenes, viewport input, undo, previews, play hooks |
| `editor/viewport.hpp` | `IViewport`: what a renderer implements so the editor can show its picture |
| `editor/camera_view.hpp` | `CameraView`: a camera position and lens, passed between the editor and the renderer |
| `editor/workspace_events.hpp` | the events the editor app and its C++ extension exchange (selection, hierarchy, saving...) |

Everything here is `@api EDITOR_API` in the reference (@ref api_editor_sdk). Where it
fits in the editor's architecture is on @ref arch_editor.

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10, style=rounded];
  subgraph cluster_app { label="Editor app (C#)"; style=dashed; ui [label="Viewport control\nHierarchy, Inspector"]; }
  subgraph cluster_engine { label="Engine process, tick thread"; style=dashed;
    ext [label="Editor extension\n(workspaces)"];
    host [label="IWorkspaceHost\n(service)", shape=ellipse];
    you [label="Your extension"];
    vp [label="IViewport\n(service)", shape=ellipse];
    ren [label="Renderer extension"];
  }
  ui -> ext [label="proto events"];
  ext -> host [label="provides"];
  you -> host [label="registerTool\nregisterPreviewTicker\nregisterPlayHook"];
  ren -> vp [label="provides"];
  ext -> vp [label="setOwner, camera,\noutlines"];
  ui -> vp [label="frames\n(C# threads)"];
}
@enddot

## Building against it

Add the SDK's include folder to your target only when it's there, and compile the
editor parts out otherwise, so the same extension builds for the editor and for a
game. The engine SDK's xmake helpers have `toast_editor_include()` for this. The
editor exports its own `sdk/editor` folder as `TOAST_EDITOR_SDK` every time it
starts, and the helper returns that folder's `include/`, or nil when there's no
editor around (a game build, CI, a terminal that never saw the editor).
`xmake f --toast_editor_sdk=<folder>` overrides it. mafia-voxels' `xmake.lua` is
the pattern:

```lua
option("editor", { default = true, showmenu = true,
                   description = "Build the editor tools when the editor SDK is found" })
local editor_include = has_config("editor") and toast_editor_include() or nil

target("voxel", function()
    add_rules("toast.extension")
    -- ...
    if editor_include then
        add_includedirs(editor_include)
    else
        add_defines("VOXEL_NO_EDITOR")
        remove_files("src/voxel/editor/**.cpp")
    end
end)
```

and in C++, guard with the define:

```cpp
#ifndef VOXEL_NO_EDITOR
#include <editor/workspace_host.hpp>
#endif
```

Even compiled in, the editor code is harmless in a game: the services below don't
exist there, so `toast::services::get<editor::IWorkspaceHost>()` returns null and
your code skips itself. The define just keeps the code out of the binary.

## IWorkspaceHost: reaching the open scenes

The editor's extension provides `editor::IWorkspaceHost` as a service. Through it
you register:

| Call | What you get | Runs |
|---|---|---|
| `registerTool(IWorkspaceTool*)` | viewport input and a per-frame tick for the active scene tab | tick thread |
| `registerPreviewTicker(fn)` → id | `fn(node)` for every node of the active workspace, every frame, without pressing Play | tick thread |
| `registerPlayHook(fn)` → id | `fn()` every play-in-editor frame, between `early_tick` and `tick`, unless paused | tick thread |
| `setRulerSnapStep(step)` | the ruler snaps to your grid (mafia-voxels sets it to one voxel) | |
| `unregisterTool(tool)`, `unregister(id)` | undo the above | |
| `active()`, `find(handle)` | the active workspace, or one by handle | tick thread only |
| `instance()` | a number that changes whenever the host is recreated | |

The register and unregister calls are thread safe.

### The host can come and go

This is the part to get right. The service is provided in the editor extension's
`init` and withdrawn when it unloads, so:

- it may not exist yet when your extension loads, if yours loads first;
- it disappears and comes back, as a *new* object, whenever the editor extension
  hot-reloads, and everything you registered on the old one is gone.

So don't register once in `init`. Check every frame, and register again whenever
the host changed. Comparing `instance()` catches the case where the new host
happens to land at the same address:

```cpp
void MyExtension::earlyTick(toast::ExtensionContext&) {
    auto* host = toast::services::get<editor::IWorkspaceHost>();
    if (host == m_host && (host == nullptr || host->instance() == m_instance)) {
        return;                                    // nothing changed
    }
    m_ids.clear();                                 // they died with the old host
    m_host = host;
    if (host == nullptr) {
        return;                                    // a game, or the editor is reloading
    }
    m_instance = host->instance();
    host->registerTool(&m_tool);
    m_ids.push_back(host->registerPreviewTicker([](toast::Node& node) {
        if (auto* spinner = reflect_cast<Spinner>(&node)) {
            spinner->tick();
            return true;                           // handled: other tickers skip this node
        }
        return false;
    }));
    m_ids.push_back(host->registerPlayHook([] { MyWorld::flushQueued(); }));
    host->setRulerSnapStep(0.25f);
}

void MyExtension::unload(toast::ExtensionContext&) {
    if (auto* host = toast::services::get<editor::IWorkspaceHost>(); host == m_host && host != nullptr) {
        host->unregisterTool(&m_tool);
        for (u64 id : m_ids) {
            host->unregister(id);
        }
    }
}
```

The reference user is `mafia-voxels/src/voxel/editor/voxel_editor.cpp`.

### Preview tickers

Editing workspaces don't run gameplay ticks, which is why nothing moves in a scene
until you press Play. A preview ticker is the exception you opt into: it's called
for each node of the active workspace (and of the level drawn behind it by Show
Others) every frame. Return true if you ticked the node; the remaining tickers skip
it. Children are visited either way. Use it for things that should look alive
while editing: particle previews, animated materials, a spinning pickup.

\warning A preview ticker runs while the user edits. Don't change saved fields from
it, or every frame marks the scene modified and floods the undo history. If showing
saved fields with other values is the point, use a capture hook too.

### Capture hooks

Saving, autosaving, undo steps, Play, copy, duplicate, promote and prefab reloads
all read the scene's fields as they are at that moment. If you preview something by
writing into those fields, a capture hook keeps the preview out of all of them. The
hooks are a service of their own, `editor::ICaptureHooks`, so an older editor just
returns null. Don't preview that way without it:

```cpp
if (auto* hooks = toast::services::get<editor::ICaptureHooks>()) {
    m_capture_id = hooks->registerCaptureHook([this](editor::IWorkspace& ws, editor::CapturePhase phase) {
        if (phase == editor::CapturePhase::before) {
            putRealValuesBack(ws);
        } else {
            showPreviewAgain(ws);
        }
    });
}
```

The calls come in pairs and never nest for one workspace. Only set fields in the
hook: don't add or remove nodes, record history or throw. Undo makes every node
anew, so remember the real values by node uid. The reference user is
`toast-animative/src/anim/editor/anim_editor.cpp`.

## IWorkspace: one open scene

You get an `editor::IWorkspace&` from `active()`, `find(handle)`, or as the first
argument of every tool callback. It's valid until the workspace closes
(`IWorkspaceTool::closing` tells you when); don't keep it across frames otherwise,
keep `handle()` and look it up. Everything runs on the tick thread.

| Group | Members |
|---|---|
| Identity | `handle()`, `owner()` (the `INodeOwner` the nodes belong to), `root()` |
| Selection | `focused()`, `select(node)`, `find(uid)` |
| Mouse | `mouse()` (viewport pixels), `mouseRay(mouse)` (a world ray, if the camera is known), `translateSnap()` (the Move snap step, 0 when off) |
| Undo | `record(entry, mutation)` |
| Tree edits | `createNode(parent, type)`, `allocateNode(type)`, `duplicateNode(source, parent, after_source)`, `retypeNode(node, type, keep_fields)`, `promoteNode(node, path)`, `reparent(node, parent, index)`, `detach(node)`, `destroyTree(root)`, `uniqueChildName(parent, base)` |
| UI | `refreshHierarchy()`, sends the tree to the Hierarchy panel after you changed it |

### Undo: record()

Tree edits through `IWorkspace` aren't undoable on their own. Wrap them in
`record`, and they become one step in the History panel:

```cpp
auto MyTool::mouseButton(editor::IWorkspace& ws, u32 button, bool pressed, int) -> bool {
    if (button != 1 || !pressed) {
        return false;
    }
    toast::Box<toast::Node> parent = ws.focused().exists() ? ws.focused() : ws.root();
    ws.record({.operation = editor::HistoryOperation::create, .subject = "Marker added"}, [&] {
        ws.createNode(parent, "toast::Node3D");
    });
    ws.refreshHierarchy();
    return true;    // the gizmo and picking don't see this click
}
```

`record` snapshots the tree, runs your lambda synchronously, snapshots again, and
sends both to the History panel. If nothing changed, no step is made. Nested
`record` calls join the outer step, so a helper that records can be called from a
bigger operation. In a play workspace history is off and the lambda just runs.

`HistoryEntry` only labels the step:

| Field | Shown as |
|---|---|
| `operation` | the icon and default wording; `change_value` unless you say otherwise. Values: `create`, `remove`, `rename`, `enable`, `change_value`, `move`, `reparent`, `retype`, `duplicate`, `spawn_prefab`, `paste`, `promote`, `call_function` (and `initial`, `cherry_pick`, `merge`, which the editor uses) |
| `node` | the Node column; leave it empty when creating, and the editor picks the first new node |
| `node_name` | looked up from `node` when empty |
| `subject` | the Operation column, like "Volume resized" |
| `previous_value`, `current_value` | the Previous and Current columns |

Because undo restores whole-tree snapshots, every node is a new object after an
undo or redo. Don't keep `toast::Box<Node>` across frames in a tool; keep uids and
`find` them. See @ref editor_manual_history for the user-facing side.

## IWorkspaceTool: viewport input

Implement `editor::IWorkspaceTool` and register it with `registerTool`. One tool
object serves every workspace, so keep per-workspace state in a map keyed by
`handle()`. Every callback runs on the tick thread, for the active workspace only,
except `cancel` and `closing`, which run for whichever workspace is closing.

| Callback | Default | Called |
|---|---|---|
| `hovering(ws)` → bool | false | true claims mouse moves (you get `mouseMove`, the gizmo stops highlighting) |
| `busy(ws)` → bool | false | true while mid-gesture, so presses reach you even over a gizmo handle |
| `mouseMove(ws)` | | on every move while `hovering` is true; read `ws.mouse()` |
| `mouseButton(ws, button, pressed, mods)` → bool | false | press or release; SDL button numbers (1 left, 2 middle, 3 right), SDL modifier mask (`mods & 0x0003` is Shift). True consumes |
| `key(ws, key, action)` | | every key event, SDL keycode, action 1 pressed, 0 released, 2 repeat. Can't consume |
| `tick(ws)` | | once per frame, after the camera moved; draw overlays here |
| `picksNodes(ws)` → bool | true | false turns click-to-select off (a paint tool, say) |
| `cancel(ws)` | | drop any gesture in progress; right before `closing` |
| `closing(ws)` | | the workspace is about to go; it's still alive, so `destroyTree` on your preview nodes works. Play sessions ending call it too |

How a click is routed:

@htmlonly
<pre class="mermaid">
flowchart TD
  C[Mouse press in the viewport] --> R{{Ruler selected<br/>and left button?}}
  R -->|yes| RU[Ruler takes it]
  R -->|no| B{{Any tool busy,<br/>or no gizmo handle<br/>under the cursor?}}
  B -->|yes| T[Each tool's mouseButton<br/>in registration order]
  T -->|one returns true| D[Consumed]
  T -->|none| G
  B -->|no| G[Extension gizmo, then transform gizmo,<br/>then click-to-select]
  G --> P{{Any tool's picksNodes false?}}
  P -->|yes| N[No selection change]
</pre>
@endhtmlonly

Mouse input is ignored entirely while the viewport shows the game camera. Keys go to
every tool, always.

The destructor is protected: you own the tool, and must unregister it before
destroying it. A full tool to read is `mafia-voxels/src/voxel/editor/voxel_tool.hpp`.

\note The C# `ViewportTool` (@ref editor_manual_extensions_tools) and the C++
`IWorkspaceTool` are separate systems. The C# one gets a strip button, an options
panel and raw pointer input on the UI thread; the C++ one gets the engine's view of
the click and can touch nodes. Real tools often use both: the C# button picks the
mode, an event tells the C++ tool, and the C++ tool does the work.

## IViewport: providing the picture

The editor doesn't render anything. It decides what to draw (which workspace, which
camera, what's selected) and moves finished frames into its window. A renderer
extension implements `editor::IViewport` and provides it:

```cpp
// only when there's no native window: the editor hosts the engine headless
if (toast::window::native() == nullptr) {
    toast::services::provide<editor::IViewport>(&m_editor_viewport);
}
```

mafia-voxels' renderer is the implementation (`src/renderer/editor_viewport.cpp`).
You only need this if you're writing a renderer.

| Member | The editor uses it to |
|---|---|
| `setOwner(owner)` | draw only one workspace's nodes |
| `setSecondaryOwner(owner, transform, hidden)`, `secondaryOwner()` | draw another level behind it (Show Others), skipping `hidden` |
| `setOutlined(uids)` | outline the selection this frame |
| `setGameView(bool)` | switch between the editor camera and the game's camera |
| `setDebugDrawEnabled(bool)` | show or hide debug drawing |
| `setCameraOverride(const CameraView*)` | render from the editor camera (null: the scene's own) |
| `activeCamera()` → `optional<CameraView>` | know where the camera is, for picking and gizmos |
| `size()`, `resize(w, h)` | follow the viewport control's size |
| `debugViews()`, `setDebugView(id)` | fill the "Change viewport mode" menu: each `DebugView` has `id`, `name`, `group` (submenu) and `tooltip` |
| `setWindowState(focused, minimized)` | let you throttle when the window is hidden |
| `requestReadback()`, `getFrame(dst, capacity, frame*)` → 1/0/−1 | copy a frame to CPU memory (new frame / none / too small) |
| `enableShared(luid, uuid)`, `disableShared()`, `getSharedFrame(frame*)`, `exportSharedSlot`, `holdSharedSlot`, `releaseSharedSlot(gen, slot, consumed)` | share GPU images with the window directly, no CPU copy |

\warning The frame transport calls (`getFrame`, the shared-slot family,
`requestReadback`, `resize`) come from the editor's C# threads, not the tick thread.
Synchronize them with your renderer.

The shared path renders into a ring of GPU images the window's compositor imports.
When the ring is rebuilt (resize, device change) `generation` goes up and every
handle exported before is invalid. The CPU path is the fallback, and can be forced
with `TOAST_VIEWPORT_READBACK=1` for debugging (@ref editor_manual_viewport).

## CameraView

A plain struct passed between the editor and the renderer:

| Field | Default | Notes |
|---|---|---|
| `position` | origin | world space |
| `rotation` | identity | identity looks along +Y with +Z up |
| `fov` | 75° | vertical |
| `near_plane` | 0.01 | |
| `far_plane` | 5000 | |

Projection is reversed-Z. The editor camera (and the `FlyCamera` debug camera when
no workspace is active) hand these to `setCameraOverride`.

## Workspace events

`workspace_events.hpp` declares the events the editor app and its C++ extension
talk through: hierarchy updates, node creation and moves, saving, selection,
history snapshots, the ruler. Each has a twin protobuf message with the same name
in `protos/workspace_events.proto` (package `proto.events`). In C++ they're
ordinary `event::send` and `event::Listener` events, so your extension can listen
to them; for example, react to `SetActiveWorkspace` to know when the user switches
tabs. Most "app to engine" events act on the active workspace only.

### Your own events across to C#

To talk to your C# extension, do what the editor does. Declare a C++ event, write a
`.proto` message with the same name, and pair them:

```cpp
// mafia-voxels/src/voxel/editor/voxel_editor_events.cpp
#include "voxel_editor_events.pb.h"
#include <toast/events/proto_event.hpp>

namespace event {

template<>
struct ProtoTraits<SetDetailTexturePreview> {
    using Proto = proto::events::SetDetailTexturePreview;
    using Event = SetDetailTexturePreview;

    static auto toProto(const Event& e) -> Proto {
        Proto p;
        p.set_uid(e.uid);
        return p;
    }

    static auto fromProto(const Proto& p) -> Event { return Event {p.uid()}; }
};

TOAST_PROTO_EVENT(SetDetailTexturePreview);

} // namespace event
```

Add `protobuf-cpp`, the `protobuf.cpp` rule and the `.proto` to your xmake target
(inside the editor-only branch, as mafia-voxels does), and compile the same
`.proto` in your C# project (@ref editor_manual_extensions). Events are matched by the
message's full protobuf name, so the C++ event, the C++ message and the C# message
must agree. The bridge itself is described in @ref arch_ffi and @ref manual_events.

## Threads, in one table

| Code | Thread |
|---|---|
| `IWorkspaceTool` callbacks, preview tickers, play hooks, `IWorkspace` | engine tick thread |
| `IWorkspaceHost` register and unregister | any |
| `IViewport` frame transport | editor C# threads |
| the rest of `IViewport` | tick thread |
| C# extension code, `ViewportTool` | UI thread |
| C# `Listener.Subscribe` handlers | tick thread (`SubscribeOnUiThread` for the UI thread) |

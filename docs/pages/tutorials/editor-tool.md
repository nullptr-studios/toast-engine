@page tutorial_editor_tool 7. An editor tool

@tableofcontents

Most engine features eventually want a window in the editor: a graph of what
the physics is doing, a list of the sounds that are playing, a button that
rebuilds the navmesh. In Toast Engine that window is a small C# project that sits next
to your extension's C++ and gets built and loaded by the editor itself. The two
halves never link against each other. They talk through protobuf messages that
both sides compile from the same `.proto` file.

This tutorial builds a **Node census**: a dockable tool with a button that asks
the engine how many nodes of each type the active scene tab holds, and shows
the answer as a list. It's small, but it goes through every piece a real tool
needs: the extension entry point, a `ToastTool`, a view model, a message going
from C# to C++, a reply coming back, a direct call into a C export, and what
happens to all of that when you edit a file and the editor reloads it.

The finished project is in `docs/examples/editor_tool/`. @ref tutorial_editor_ui
takes the same tool and rebuilds its view with the editor's own controls, so
it looks like it belongs.

You need the editor, an SDK, and the .NET 8 SDK (or newer) on your `PATH`,
because the editor runs `dotnet build` on your extension. You should have done
@ref tutorial_engine_extension, or at least know what a `.toast` manifest and the
`toast.extension` rule are.

@image html editor_tool_result.svg "The Node census tool from this tutorial, open in the bottom drawer next to Asset Browser and Logs (1) with the Coin Rush level in the scene tab. Count nodes, the checkbox and the filter (2) shape the request to the engine; the summary (3) and the counts per type (4) are the reply"

## How the pieces fit

Before any code, here's every file in the finished project and who reads it.
Two build systems touch the folder: xmake builds the C++ into a DLL the engine
loads, and `dotnet` builds the C# into an assembly the editor loads. The
`.proto` file is the only thing they share.

@dot
digraph census {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [fontname=Helvetica, fontsize=9, color="#888888", fontcolor="#aaaaaa"];

  manifest [label="census.toast\nid, namespace", color="#E5322D"];
  proto    [label="protos/census_events.proto\nthe shared messages", color="#E5322D"];
  cpp      [label="src/census/*.cpp\nextension, proto traits"];
  xm       [label="xmake.lua"];
  csproj   [label="editor/census.editor.csproj"];
  cs       [label="editor/*.cs, *.axaml\nextension, tool, view model, views"];

  xmake  [label="xmake + protoc", shape=ellipse, fillcolor="#203a20"];
  dotnet [label="dotnet build + Grpc.Tools", shape=ellipse, fillcolor="#20303a"];
  dll    [label="com_toast_docs_census.dll", fillcolor="#1e1e1e"];
  asm    [label="census.editor.g<n>.dll", fillcolor="#1e1e1e"];
  engine [label="Engine\n(inside the editor)", shape=ellipse, fillcolor="#3a2020"];
  editor [label="Editor UI", shape=ellipse, fillcolor="#20303a"];

  manifest -> xmake; xm -> xmake; cpp -> xmake; proto -> xmake [label="C++ classes"];
  proto -> dotnet [label="C# classes"]; csproj -> dotnet; cs -> dotnet;
  xmake -> dll -> engine;
  dotnet -> asm -> editor;
  editor -> engine [label="RequestNodeCensus", color="#E5322D", fontcolor="#E5322D"];
  engine -> editor [label="NodeCensusReport", color="#E5322D", fontcolor="#E5322D"];
}
@enddot

The editor is a C# Avalonia application with the engine running inside it as a
native library. Your C++ extension loads into that engine exactly as it would
in a game. Your C# extension loads into the editor's process too, in its own
collectible load context, so the editor can throw it away and load a new build
without restarting. Neither side can see the other's types; they can only
exchange messages (and, for the rare case where a message is too slow, call a
plain C export, which step 9 shows).

\hood
The editor finds extensions by looking for the first `.csproj` in the `editor/`
folder of every loaded extension (`EditorExtensionManager.EditorProjectOf`). It
builds it into `<project>/.toast/cache/editor_extensions/<id>/<n>/`, where `n`
goes up with every build, and names the assembly `census.editor.g<n>` so two
generations can sit in memory while the old one unloads. Extensions with
`editor_only = true` in their manifest skip the native DLL entirely and only
contribute the C# half. @ref arch_editor draws the whole process.
\endhood

## Step 1: start from the template's editor folder

Copy `toast-extension-template` to a new folder called `census` (anywhere; a
sibling of your game project is convenient). The template already has the
layout we need: a manifest, an `xmake.lua`, an empty extension in `src/`, and
an `editor/` folder holding an empty extension.

Rename the files so they say what they are:

| Template | Census |
|---|---|
| `example.toast` | `census.toast` |
| `src/example/example_extension.cpp` | `src/census/census_extension.cpp` |
| `editor/example.editor.csproj` | `editor/census.editor.csproj` |
| `editor/ExampleExtension.cs` | `editor/CensusExtension.cs` |

Then fill in the manifest. The `id` decides the DLL name
(`com_toast_docs_census.dll`) and the `namespace` decides the export macro
(`CENSUS_API`) and the Lua table, so pick both carefully; renaming later means
touching every file that uses the macro.

@include editor_tool/census.toast

Finally, add the folder to your game project's dependencies so the editor
loads it. Paths are relative to the project's `.toast` file:

```toml
dependencies = ["../census"]
```

Open the project. The log shows the extension building, then a line from the
extension manager. With the template's empty extension it reads
`Editor tools of com.toast.docs.census loaded (0 viewport, 0 toast)`. That
line is your first check that the C# side builds; if it says
`failed to build` instead, the compiler output follows it in the log.

## Step 2: the messages

Everything the tool and the engine say to each other is a protobuf message.
Put them in `protos/census_events.proto`:

@include editor_tool/protos/census_events.proto

A few rules here aren't protobuf rules but Toast Engine rules, and breaking them
fails quietly:

- **The package and message name is the event's identity.** The C# side sends
  `proto.events.RequestNodeCensus`; the engine looks that full name up in its
  table of registered events. Two extensions declaring the same full name
  collide, so give messages names nobody else will pick.
- **`optimize_for = LITE_RUNTIME`.** The engine links the lite protobuf
  runtime. A full-runtime message compiles but fails to link.
- **Field names become C# property names.** A repeated field called `types`
  would become `Types`, which C# already uses for something else on generated
  messages. That's why the list is called `counts`.

## Step 3: build the C++ with protobuf

The `xmake.lua` gains two `add_requires` lines and the `protobuf.cpp` rule:

@snippet editor_tool/xmake.lua protobuf

The `cxxflags` and `abseil` configuration must match the engine's and the
editor's exactly, because xmake treats a package with different configs as a
different package. Matching means the build reuses the copy that's already in
your xmake cache instead of compiling protobuf for twenty minutes, and it
means your DLL uses the same protobuf runtime as the engine. Two different
runtimes in one process is a crash waiting to happen.

The extension also wants the editor's C++ headers, so it can ask which scene
tab is active. Those come from the editor's install, in `sdk/editor/include`.
`toast_editor_include()`, one of the SDK's xmake helpers, finds the folder
through `TOAST_EDITOR_SDK`, which the editor sets when it starts. When there's
no editor it returns nil and we build without editor support:

@snippet editor_tool/xmake.lua editor_sdk

\note A game ships without the editor, and the player never loads
`editor/`. An extension that includes editor headers still loads in the
player as long as it only calls editor code through a service lookup that
returns null outside the editor, which is what step 5 does.
@ref editor_extensions_cpp covers the editor's C++ SDK in full.

## Step 4: events and proto traits

The C++ side doesn't pass protobuf classes around. It uses ordinary event
structs and a small traits class per message that converts in both
directions. The structs:

@snippet editor_tool/src/census/census_events.hpp events

The traits teach the proto bridge how to convert, and `TOAST_PROTO_EVENT`
registers the pair when the DLL loads:

@snippet editor_tool/src/census/census_events.cpp traits

Once a type is registered, both directions work without any more code. When
C# sends a `RequestNodeCensus`, the bridge parses it, calls `fromProto`, and
queues the event like any other `event::send`. When C++ sends a
`NodeCensusReport`, the bridge calls `toProto` and forwards the bytes to every
C# listener subscribed to that message.

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant UI as Avalonia UI thread
  participant VM as CensusViewModel
  participant Q as Event queue (engine)
  participant Ext as CensusExtension (C++)
  UI->>VM: click "Count nodes"
  VM->>Q: Events.Send(RequestNodeCensus)
  Note over Q: queued, returns 0
  Q->>Ext: next frame's poll: fromProto, then the listener runs
  Ext->>Ext: walk owners, count the active tab
  Ext->>Q: event::send(NodeCensusReport)
  Q->>VM: following poll: toProto, bytes to C#
  VM->>UI: SubscribeOnUiThread posts OnReport
  UI->>UI: Rows and Summary update
</pre>@endhtmlonly

Notice the round trip takes two frames: one to deliver the request, one to
deliver the answer. In the editor that's a few milliseconds. It also means the
request and the reply are never on the same call stack, so the tool must not
wait for the reply; it fires the request and lets the reply update the view
whenever it lands.

| `Events.Send` returns | Meaning | What to check |
|---|---|---|
| `0` | Queued. | Nothing; the reply comes later. |
| `-1` | No loaded module registered a C++ type for that message name. | Is the extension loaded? Is `TOAST_PROTO_EVENT` in a `.cpp` that's compiled? Did the package name change on one side only? |
| `-2` | The bytes didn't parse as that message. | The two sides compiled different versions of the `.proto`, or two messages share a full name. Rebuild both halves. |

\hood
`TOAST_PROTO_EVENT(T)` expands to a static `ProtoAutoRegister<T>` object, so
registration happens during the DLL's static initialization and is undone
when the DLL unloads. Use one per line: the macro makes its variable name
from `__LINE__`. The registry is keyed by the protobuf full name, so the C++
struct's own name is irrelevant to the C# side. @ref manual_events covers
event priorities and consumption; @ref arch_events covers the bridge's
threading and the byte layout of the queue.
\endhood

## Step 5: answer the request

The extension subscribes in `init`, builds a report, and sends it:

@snippet editor_tool/src/census/census_extension.cpp extension

The listener lives in a `unique_ptr` because `event::Listener` can't be moved
and because we want to drop the subscription in `destroy`, before the DLL
unloads, rather than relying on static destruction order. Its callback runs on
the engine's tick thread (the main thread in a game, the editor's engine thread
in the editor) during the event poll at the start of a frame, before any node
ticks. That timing matters for what we do next.

The first half of the report lists every node owner. An owner is anything that
holds a node tree: the World, each open editor tab, each preview window.
`toast::owners::forEach` is safe from any thread:

@snippet editor_tool/src/census/census_extension.cpp owners

The second half counts the active tab's nodes by type. We get the tab from the
editor's `IWorkspaceHost` service, which only exists while the editor runs;
in a game the lookup returns null and the report simply has no counts:

@snippet editor_tool/src/census/census_extension.cpp count

`children()` returns the child list without taking a lock, which is only safe
while nothing can add or remove children. The event poll is one of those
moments: node ticks haven't started and loaders publish their trees between
phases. If you ever move this code into a node's `tick` or onto a worker,
switch to `childrenSnapshot()`. @ref manual_ticking lists exactly which phases
allow what.

\note The type name comes from the node's reflection info, so it's the C++
name the reflection generator saw: `toast::Node3D`, `minphys::RigidBox` and so
on. A node with a Lua script attached is still counted under its C++ type.

## Step 6: build the native half

From the `census` folder, in a terminal opened after the editor has run once
(so `TOAST_SDK` and `TOAST_EDITOR_SDK` are set):

```sh
xmake f -y -m releasedbg
xmake build
```

You'll rarely run this yourself: the editor builds a local extension when the
project opens and again whenever a file under `src/` changes, logging
`Sources of com.toast.docs.census changed, recompiling`. Building by hand is
still the fastest way to read compiler errors.

\note On Windows, build from PowerShell or cmd. Git Bash makes xmake pick
the `mingw` platform, and you get a `libcom_toast_docs_census.dll` the engine
won't load.

## Step 7: the C# project

The extension's project file is the template's, plus two items that compile the
same `.proto` for C#:

@include editor_tool/editor/census.editor.csproj

Everything else (the target framework, Avalonia, CommunityToolkit.Mvvm, the
reference to `editor.dll`) comes from `EditorExtension.props` in the editor's
SDK folder. The fallback block at the top lets your IDE build the project
too: it reads `TOAST_EDITOR_SDK`, so once the editor has run, Rider or Visual
Studio find the props.

| Property | Set by | Effect |
|---|---|---|
| `ToastEditorDir` | the editor, or `TOAST_EDITOR_SDK` | Where `EditorExtension.props`, `editor.dll` and the preview host live. Must end with a slash. |
| `ToastEditorLoad` | the editor (`true`) | Builds a plain library the editor loads. Without it, an IDE build makes a small preview executable that starts the editor with your extension. |
| `AssemblyName` | the editor (`<name>.g<n>`) | A fresh name per build, so the old generation can unload while the new one loads. |
| `BaseIntermediateOutputPath` | the editor | Keeps `obj/` in the project cache, out of your source folder. |
| `ToastExt_<id>` | the editor, one per loaded extension | Source folder of every extension, so one extension can reference another's `.proto` files. Dots in the id become underscores. |

\hood
This is the exact command the editor runs (`EditorExtensionManager.BuildAndLoad`),
which you can paste to reproduce a build failure outside the editor:

```sh
dotnet build editor/census.editor.csproj -c Release \
  -o <project>/.toast/cache/editor_extensions/com.toast.docs.census/<n> \
  -p:AssemblyName=census.editor.g<n> -p:ToastEditorLoad=true \
  -p:BaseIntermediateOutputPath=<project>/.toast/cache/editor_extensions/com.toast.docs.census/obj/ \
  -p:ToastEditorDir=<editor>/sdk/editor/ -nologo -v:q -clp:ErrorsOnly
```

The example's `xmake.lua` has an `editor-extension` target that runs the same
build, so a plain `xmake` from the example folder checks both halves:

@snippet editor_tool/xmake.lua extension_check
\endhood

## Step 8: the extension and the tool

The entry point is any public class implementing `IEditorExtension`. The editor
finds it by reflection, makes one instance, and calls `Register` with a host
object that's your only handle on the editor:

@snippet editor_tool/editor/CensusExtension.cs extension

We register the tool twice, once plain and once with the polished view from
@ref tutorial_editor_ui, so you can open both and compare. A real extension
registers each tool once.

A `ToastTool` describes one dockable panel. The editor reads its identity
once, keeps a placeholder in the dock for the whole session, and asks for a
fresh view every time the extension loads:

@snippet editor_tool/editor/CensusTool.cs tool

`Id` keys the saved layout, so changing it makes the editor treat it as a new
tool and forget where the user docked the old one. `Title` is the tab text and
the entry under the **Tools** menu. `Icon` is any
[Lucide](https://lucide.dev/icons/) icon name in PascalCase. `Placement`
picks the bottom drawer (`ToolPlacement.Toast`) or a side dock
(`ToolPlacement.Side`). @ref tutorial_editor_tool_reference lists every
member with its default and when the editor calls it.

@dot
digraph lifecycle {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [fontname=Helvetica, fontsize=9, color="#888888", fontcolor="#aaaaaa"];
  reg   [label="Register(host)\nAddToastTool"];
  view  [label="CreateView()"];
  rest  [label="RestoreState(saved)"];
  shown [label="Shown()"];
  use   [label="in use", shape=ellipse, fillcolor="#203a20"];
  save  [label="SaveState()"];
  disp  [label="Disposed()"];
  old   [label="assembly unloads", fillcolor="#1e1e1e"];
  reg -> view -> rest -> shown -> use;
  use -> save [label="a .cs/.axaml\nfile changed"];
  save -> disp -> old;
  old -> reg [label="new build", style=dashed, color="#E5322D", fontcolor="#E5322D"];
}
@enddot

`SaveState` and `RestoreState` carry a string across that reload. We use it
for the filter text, so editing the extension's code doesn't wipe what the user
typed. `RestoreState` runs after `CreateView`, so the view model already
exists when it arrives.

`Disposed` is the one member you must get right. The editor can only unload
your assembly when nothing outside it still points into it, and a native
event subscription is exactly such a pointer. Dispose the listener there, or
the old generation stays in memory forever and its handlers keep firing next
to the new ones.

## Step 9: the view model

The view model holds the state the views bind to, sends the request, and
handles the reply:

@snippet editor_tool/editor/CensusViewModel.cs vm

Three things in there are specific to the editor.

**`SubscribeOnUiThread`, called in `Refresh`.** Native events arrive on the
engine's tick thread. Avalonia controls (and `ObservableCollection`s bound to
them) may only be touched from the UI thread, so `SubscribeOnUiThread` posts
each message there for you. Plain `Subscribe` runs the handler on the tick
thread, which is right when the handler only calls engine functions and wrong
the moment it touches the UI. We subscribe again before every request rather
than once in the constructor, for a reason that isn't obvious: subscribing
silently does nothing while the C++ module that registered the message isn't
loaded, and a native hot reload registers the message anew. A listener holds
one subscription per message type and a second call replaces the first, so
re-subscribing is free and always current.

**The partial `On...Changed` methods.** CommunityToolkit.Mvvm generates a
property from each `[ObservableProperty]` field and calls these hooks when the
value changes. Ticking **Include disabled** sends a new request straight away;
typing in the filter only re-filters the last report, without asking the
engine again.

**The C export.** `OwnerCount` calls `census_owner_count` in the DLL directly,
on the tick thread, and waits for the result:

@snippet editor_tool/src/census/census_extension.cpp export

Exports are for small synchronous questions where a two-frame round trip
would be awkward. They have a cost: the delegate points into one specific
build of the DLL, and a native hot reload replaces that build. So
`OwnerCount` looks the export up on every call instead of keeping it in a
field. `OnTickThread` blocks the UI thread until the engine gets to it, which
is fine for a counter and bad for anything slow.

| | Proto events | C export |
|---|---|---|
| Direction | Both ways | C# calls C++ only |
| Timing | Asynchronous, next frame | Synchronous, blocks the caller |
| Thread on the C++ side | Tick thread, during the event poll | Whatever thread calls it; `OnTickThread` makes that the tick thread |
| Survives a native hot reload | Yes, the registry follows the DLL | Only if you look it up again after the reload |
| Data | Anything protobuf can describe | C types: numbers, pointers, a buffer you fill |

## Step 10: a first view

The first view uses nothing but stock Avalonia controls, so you can see how
the bindings line up with the view model before styling gets in the way:

@snippet editor_tool/editor/CensusView.axaml view

`x:DataType` on the `UserControl` turns on compiled bindings (the props file
enables them by default). A typo in a binding path is then a build error with
a line number instead of a silent empty field at runtime.

Save the file. Within a second the editor rebuilds the extension; the log says
`Editor tools of com.toast.docs.census loaded (0 viewport, 2 toast)` and the
tools appear under **Tools**. Open **Node census (basic)**, open a scene tab,
and press **Count nodes**.

@image html editor_tool_basic_view.svg "The basic census view after pressing Count nodes: the button row (1), the summary line (2), and the counts as a plain ItemsControl (3). Stock Avalonia controls, no styling yet"

It works, and it looks like a debug panel from 2005: default Fluent spacing,
a 32-pixel button, a font size that doesn't match the inspector next to it.
@ref tutorial_editor_ui fixes all of that.

## Step 11: hot reload, both halves

You now have two independent reload loops, and it helps to know which one a
change triggers.

| You edit | What rebuilds | What survives |
|---|---|---|
| `editor/*.cs`, `*.axaml`, the `.csproj` | The C# extension, 600 ms after the last save | The dock layout, whatever `SaveState` returned |
| `src/**` | The native extension, 1.5 s after the last save | The World and open tabs (the engine stashes and restores them). The proto types register again when the new DLL loads, which is why the view model re-subscribes per request. |
| `protos/*.proto` | The native extension only | As for `src/**`. The extension watcher only looks inside `editor/`, so save a file there too (or reopen the project) to regenerate the C# classes; until both sides agree, `Events.Send` can return -2. |

Try it: change the summary text in `CensusViewModel.cs` and save while the tool
is open. The panel shows "Reloading the tool..." for a moment and comes back
with your filter text intact. Then change the C++ to count only enabled nodes
regardless of the checkbox, save, and press the button again.

\hood
The extension watcher ignores everything outside `editor/` and only reacts to
`.cs`, `.axaml`, `.axaml.cs` and `.csproj` files. The native watcher does the
opposite: it ignores `editor/` (and `build/`, `.xmake/`, `bin/`, `obj/`,
`include/`), and reacts to C and C++ sources and headers, `.proto` files,
the manifest and `xmake.lua`. Native hot reload only runs for extensions whose source lives on
your disk (a folder dependency), not for ones installed from git. While a
native reload runs, the C# extension stays loaded; any C export delegate it
cached would point into the unloaded DLL, which is why step 9 looks exports up
per call.
\endhood

## When it doesn't work

| Symptom | Cause |
|---|---|
| No "Editor tools of ..." line at all | The extension isn't a dependency of the open project, or `editor/` has no `.csproj`. |
| `Editor tools of ... failed to build` | Compiler output follows in the log. Paste the command from step 7 into a terminal to iterate faster. |
| The tool is listed but shows "The tool failed to create its view" | `CreateView` threw. The message is in the panel and the log. A missing `InitializeComponent` or a XAML parse error are the usual ones. |
| "The engine side isn't loaded" in the summary | `Events.Send` returned -1. See the table in step 4. |
| Replies arrive twice after a few edits | A previous generation's listener is still alive. Check `Disposed`. |
| Requests go out (`Send` returns 0) but no reply ever arrives | The subscription was made before the native module loaded, or before a native reload. Subscribe again, as `Refresh` does. |
| An `InvalidOperationException` about the calling thread | A handler subscribed with `Subscribe` touched the UI. Use `SubscribeOnUiThread`. |

## Going further

- **toast-input**'s `editor/` folder is the next step up: an extension that
  registers its own asset type (haptic patterns, `AddAssetType`) and a tool
  that edits those assets (`AssetTypes` and `OpenAsset` on its `ToastTool`).
- **mafia-physics** has a performance tool (`PhysicsPerfTool.cs`) that polls
  the engine on a timer and draws graphs, a good model for anything that
  watches live data.
- **mafia-voxels** sends render requests from C# to C++ through proto events
  in both directions (`protos/render_events.proto`) and swaps the inspector's
  layout with an `InspectorProfile`.
- **toast-curves** is a full asset editor: a tool that opens assets, tracks
  dirty state, saves, and autosaves.
- Viewport tools (`AddTool`), toolbar items, editor actions you trigger from a
  C++ attribute, and custom asset openers are covered in
  @ref editor_manual_extensions.

@subpage tutorial_editor_tool_reference

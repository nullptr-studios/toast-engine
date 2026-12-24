@page editor_manual_extensions Writing editor extensions in C#

@tableofcontents

An extension can bring its own editor UI: a panel, an asset type with its own
editor, a viewport tool, a toolbar button, a panel in Project Settings. That UI is
an **editor extension**, a small C# project in the extension's `editor/` folder. The
editor builds it with `dotnet build` when the extension loads, loads the assembly,
and rebuilds and reloads it every time you save one of its files, without closing
the project.

Every tool in our own extensions is one of these: toast-input's Haptics
Editor, toast-curves' Curve Editor, mafia-physics'
profiler, and all of mafia-voxels' palette, voxel and lighting tools. They're the
best examples there are, and this page points into them a lot.

| Page | Covers |
|---|---|
| this one | the project, the lifecycle, `IEditorHost`, talking to native code |
| @subpage editor_manual_extensions_tools | dock panels, asset types and editors, viewport tools, toolbar items, settings panels |
| @subpage editor_manual_extensions_inspector | how to change how fields are edited: reflection attributes, action buttons, schemas, custom inspectors |
| @ref editor_extensions_cpp | the C++ side: viewport providers, workspace tools, undo, workspace events |
| @subpage editor_extensions_reference | every member of every extension type, C# and C++, in tables |

If you'd rather follow along building one, @ref tutorial_editor_tool does that
step by step.

## Setting up the project

Put a `.csproj` in `editor/` next to the extension's manifest. Only the first
`.csproj` found there is built. This is toast-input's, the one to copy:

```xml
<Project Sdk="Microsoft.NET.Sdk">
  <!-- the editor passes ToastEditorDir; an IDE finds TOAST_EDITOR_SDK (the editor sets it when it starts)
       or a toast-editor build next to this repo -->
  <PropertyGroup>
    <ToastEditorDir Condition="'$(ToastEditorDir)' == '' and '$(TOAST_EDITOR_SDK)' != ''">$([MSBuild]::EnsureTrailingSlash('$(TOAST_EDITOR_SDK)'))</ToastEditorDir>
    <ToastEditorBuild>$(MSBuildThisFileDirectory)..\..\toast-editor\build\windows\x64\</ToastEditorBuild>
    <ToastEditorDir Condition="'$(ToastEditorDir)' == '' and Exists('$(ToastEditorBuild)debug\sdk\editor\EditorExtension.props')">$(ToastEditorBuild)debug\sdk\editor\</ToastEditorDir>
    <ToastEditorDir Condition="'$(ToastEditorDir)' == '' and Exists('$(ToastEditorBuild)release\sdk\editor\EditorExtension.props')">$(ToastEditorBuild)release\sdk\editor\</ToastEditorDir>
    <ToastEditorDir Condition="'$(ToastEditorDir)' != ''">$([MSBuild]::EnsureTrailingSlash('$(ToastEditorDir)'))</ToastEditorDir>
  </PropertyGroup>
  <Import Project="$(ToastEditorDir)EditorExtension.props" />   <!-- (1) -->
  <PropertyGroup>
    <RootNamespace>editor.Haptics</RootNamespace>
    <AssemblyName>toast-input.editor</AssemblyName>          <!-- (2) -->
  </PropertyGroup>
</Project>
```

1. `EditorExtension.props` ships with the editor in `sdk/editor/`. It sets
   `net8.0`, nullable, C# 12, unsafe code and compiled Avalonia bindings, and
   references `editor.dll` and the same packages the editor uses: Avalonia 12,
   Dock, CommunityToolkit.Mvvm, Google.Protobuf, Lucide.Avalonia, Tomlyn,
   JsonSchema.Net, System.Text.Json and a few more. Don't add your own versions
   of those; the editor's copies are the ones loaded.
2. Any assembly name works. `<extension>.editor` is the convention.

The props file behaves differently depending on who builds:

| Built by | What you get |
|---|---|
| the editor (it sets `ToastEditorLoad=true`) | a library; `editor.dll` and the host packages are compile-only and not copied |
| your IDE | a `WinExe` that starts `editor.exe` when you press Run, and has the editor's theme for the XAML previewer |

So pressing Run or Debug in Rider or Visual Studio opens the editor, which then
builds and loads your extension from source. Attach the debugger to that process if
it didn't attach itself. If the IDE build can't find the editor it fails with "No
Toast Editor at ..., open the Toast Editor once (it sets TOAST_EDITOR_SDK) or build
toast-editor". The variable only reaches an IDE started after the editor ran, so
restart Rider or Visual Studio if it was already open.

\note You need the .NET 8 SDK and `dotnet` on your `PATH`. Without it the Extensions
page shows the extension as "Failed" and the log says why.

### Using another extension's C# code

An editor extension can't reference another extension's assembly (they load and unload
independently). Share source files instead. For each extension the project
loads, the editor passes `ToastExt_<id with dots as underscores>` pointing at its
source folder, so toast-input compiles toast-curves' shared curve canvas into
itself like this:

```xml
<PropertyGroup>
  <!-- the IDE fallback: the checkout next to this repo -->
  <ToastExt_com_nullptr_toast_curves Condition="'$(ToastExt_com_nullptr_toast_curves)' == ''">$(MSBuildThisFileDirectory)..\..\toast-curves\</ToastExt_com_nullptr_toast_curves>
</PropertyGroup>
<ItemGroup>
  <Compile Include="$(ToastExt_com_nullptr_toast_curves)editor\Shared\**\*.cs" LinkBase="Shared" />
</ItemGroup>
```

Put the extension in your manifest's dependencies too, so it's guaranteed to be
there.

### Protobuf events

To exchange your own events with C++, compile the `.proto` the C++ side uses.
mafia-voxels does it like this:

```xml
<ItemGroup>
  <PackageReference Include="Grpc.Tools" Version="2.80.0" PrivateAssets="all" />
  <Protobuf Include="..\protos\voxel_editor_events.proto" GrpcServices="None" Link="Protos\voxel_editor_events.proto" />
</ItemGroup>
```

See [Talking to native code](#editor_extensions_native) below.

## The smallest extension

The editor creates the first non-abstract class implementing `IEditorExtension` that
has a public parameterless constructor, and calls `Register` on the UI thread:

```cs
using Avalonia.Controls;
using editor.Extensions;

namespace editor.Hello;

public sealed class HelloExtension : IEditorExtension {
    public static IEditorHost? Host { get; private set; }   // (1)

    public void Register(IEditorHost host) {
        Host = host;
        host.AddToastTool(new HelloTool());                  // (2)
        host.Log("hello loaded");
    }

    public void Unregister() => Host = null;                 // (3)
}

sealed class HelloTool : ToastTool {
    public override string Id => "hello";
    public override string Title => "Hello";
    public override string Icon => "Hand";                   // any Lucide icon name
    public override Control CreateView() => new TextBlock { Text = "Hello from my tool" };
}
```

1. Keeping the host in a static is what every official extension does: tools and view
   models need it later to log or to call native code.
2. Everything added through `host.Add*` is removed for you when the extension
   unloads.
3. Anything you set up *outside* the host must be undone here. More on that below.

Save, and "Hello" appears in the **Tools** menu. Open it, and it shows up in the
drawer.

@image html editor_extensions_hello.svg "The smallest extension, loaded. (1) The separator: panels above it (extension tools with Placement Side join them), drawer and window tools below. (2) Hello, with the Hand icon from the Icon property; the tick means it is open. (3) Its tab in the drawer, titled from Title. (4) The TextBlock that CreateView returned"

## Build, load, reload

@htmlonly
<pre class="mermaid">
sequenceDiagram
  participant E as Engine
  participant M as Editor (extension manager)
  participant D as dotnet build
  participant P as Your extension
  E->>M: extension loaded
  M->>D: build editor/*.csproj into .toast/cache/editor_extensions/#lt;id#gt;/#lt;n#gt;/
  D-->>M: #lt;name#gt;.g#lt;n#gt;.dll
  M->>P: new load context, create IEditorExtension, Register(host)
  Note over M: announces tools, toolbar items, settings panels
  Note over P: you save a .cs, .axaml or .csproj
  M->>M: 600 ms with no more changes
  M->>D: build generation n+1
  D-->>M: ok
  M->>P: old: SaveState, Disposed, Unregister
  M->>P: unload old context, load new, Register, CreateView, RestoreState
</pre>
@endhtmlonly

Each build goes to a new numbered folder, `.toast/cache/editor_extensions/<id>/<n>/`,
and the assembly is renamed `<name>.g<n>`, so the new one can load while the old
one is still in memory. The previous build is only swapped out once the new one has
built. If the build fails, the old extension keeps running and the error shows in the
Extensions page ("Failed" and the first error line) and the log.

What builds and loads an extension:

- the extension loading (project open, adding it, switching it on): a first build;
- saving a `.cs`, `.axaml` or `.csproj` under `editor/`: a rebuild, after 600 ms
  with no further change. Files under `editor/bin` and `editor/obj` don't count.

Switching the extension off, or removing it, unloads the extension. Builds run one at
a time across all extensions.

F7, "Rebuild every extension..." and the reload button on an extension's card
rebuild the native extension first. Once that's reloaded, every C# extension of the
rebuilt extensions that was loaded is rebuilt and reloaded too, so one key picks
up changes on both sides. A C# extension that wasn't loaded (its extension is off, or
its last build failed) is left alone. Saving one of its files still rebuilds just
the extension, without touching the native side.

### What survives a reload

The tool's **dock tab** survives: the editor keeps a placeholder per tool id for
the whole session, showing "Reloading the tool..." while the extension is away, and
puts the new tool in it. Your layout doesn't jump around.

The tool's **state** survives if you carry it: return a string from
`ToastTool.SaveState()` (the open file, the scroll position) and you get it back
in `RestoreState(string?)` on the new instance. `RestoreState` runs *after*
`CreateView`, so the view and its view model exist and can be used directly.
toast-input saves `"<uid>|<path>"` and reopens the file; if it had unsaved edits, it
writes them to the file's autosave first and loads them from there. State only carries across
reloads in one session; it isn't saved to disk.

**Nothing else** survives. Statics are reset (it's a new assembly), and so are
view models.

\warning The old assembly can only be unloaded if nothing holds on to it. Every
event handler you subscribe on an editor singleton, every timer, every `Listener`,
and every background thread that's still running keeps the old assembly alive.
At best that leaks memory; at worst the old code keeps running and reacting to
events alongside the new one. Undo all of it in `Unregister()` (or
`ToastTool.Disposed()`). mafia-voxels disposes its event `Listener` there; follow
that pattern.

### When the engine side reloads

A native hot reload (F7, or the automatic one for local-folder extensions) swaps
your extension's module but leaves the C# extension loaded. Anything the extension got
from the old module is stale afterwards, which is why you mustn't keep function
pointers from `Export` (below) between calls. Look them up each time.

## IEditorHost

Everything an extension can do goes through the host it's given in `Register`:

| Member | Does | Details |
|---|---|---|
| `ExtensionId` | your extension's id, e.g. `com.toast.input` | |
| `ProjectPath` | the open project's folder | |
| `ExtensionFolder` | your extension's source folder (the one holding `editor/`) | load files you ship from here |
| `AddToastTool(tool)` | a dockable panel or window | @ref editor_manual_extensions_tools |
| `AddTool(tool)` | a viewport tool | @ref editor_manual_extensions_tools |
| `AddAssetType(type)` | an asset type in the browser and New menu | @ref editor_manual_extensions_tools |
| `AddEditorOpener(editorTool, open)` | opens assets in something that isn't a dock tool | @ref editor_manual_extensions_tools |
| `AddToolbarItem(id, create, order)` | a control on every scene tab's toolbar | @ref editor_manual_extensions_tools |
| `AddSettingsPanel(pageKey, create)` | a panel at the top of a Project Settings page | @ref editor_manual_extensions_tools |
| `AddBuildStep(name, run)` | a last step of every game build | @ref editor_manual_extensions_tools |
| `AddEditorAction(id, action)` | handles a node's action button in the Inspector | @ref editor_manual_extensions_inspector |
| `AddDynamicSchema(schema)` | builds the Data Editor's form for an asset type at runtime | @ref editor_manual_extensions_inspector |
| `AddAssetCompatibility(slot, accepted)` | lets asset fields of one type accept another | @ref editor_manual_extensions_inspector |
| `Export<TDelegate>(name, extensionId)` | binds a C function exported by your native module, or another extension's | below |
| `OnTickThread<T>(work)` | runs `work` on the engine's tick thread and waits | below |
| `Log(msg)`, `LogWarning(msg)` | log lines prefixed with `[your id]` | |

\warning Tools, toolbar items and settings panels are only announced once, right
after `Register` returns. Adding them later stores them but nothing shows. Add
everything in `Register`.

An exception thrown from `Register` fails the load, and the message shows on the
Extensions page. Exceptions from `Unregister`, `Disposed` and editor actions are
logged and ignored.

@anchor editor_extensions_native
## Talking to native code

The C# extension runs in the editor process, on the UI thread, and the engine runs
on its own tick thread in the same process. There are two ways across.

### Calling an exported C function

Export a C function from your extension's native module:

```cpp
// toast-input/src/input/ffi.cpp
extern "C" {
TOAST_EXTENSION_EXPORT void toast_haptics_test(const char* toml_text) noexcept {
    // parse the TOML, build a Haptic, play it on the first gamepad
}
}
```

Declare a matching delegate in C# and bind it with `Export`:

```cs
[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
public delegate void HapticsTest([MarshalAs(UnmanagedType.LPUTF8Str)] string toml);

// in the view model, when the user presses "Test":
HapticsExtension.Host?.Export<HapticsTest>("toast_haptics_test")?.Invoke(m_haptic.Serialize());
```

`Export` returns `null` if the module or the function isn't there. Look it up
every time you call it: a native hot reload loads a new module and an old pointer
would point into freed memory. Pass another extension's id as the second argument
to call into it instead.

The call runs on the UI thread. If the function touches the world, nodes or
anything else the tick thread owns, wrap the call in `Host.OnTickThread(() => ...)`,
which runs it between ticks and waits for the result. Keep that short: the UI is
frozen while it waits.

### Events

For anything that isn't a direct call (the engine telling the editor something
happened, or a fire-and-forget request), use protobuf events, the same mechanism
the editor itself is built on. Define the message in a `.proto`, pair it with a C++
event on the native side (`TOAST_PROTO_EVENT`, see @ref editor_extensions_cpp), and
on the C# side:

```cs
using editor.Engine;

// send: returns 0 when delivered
Events.Send(new VoxelBake { Target = node.Uid, Path = path });

// receive: keep the Listener and dispose it in Unregister
s_listener = new Listener();
s_listener.SubscribeOnUiThread<VoxelBakeCompleted>(OnBakeCompleted);
```

`Subscribe` runs the handler on the engine thread that sent the event;
`SubscribeOnUiThread` posts it to the UI thread, which is what you want for
anything that touches controls. Events are matched between C++ and C# by the
message's full protobuf name. More on events in @ref arch_ffi.

## Real extensions to read

| Extension | Look at it for |
|---|---|
| toast-input `editor/` | the smallest complete example: an asset type, a drawer tool with save, dirty state, autosave and reload state, and an `Export` call |
| toast-curves `editor/` | an asset editor with a custom canvas, and `Shared/` code other extensions compile in |
| mafia-physics `editor/` | a profiler built on the tool kit (`ToolView`, `ToolViewModel`) |
| mafia-voxels `editor/` | everything else: openers, a dynamic schema, toolbar items, a settings panel, editor actions, asset compatibility, protobuf events, custom inspectors, a whole second editor window with its own viewport |

## Troubleshooting

| Symptom | Likely cause |
|---|---|
| "Failed" on the Extensions page | build error (first line shown; full output in the log), or `dotnet` missing |
| Loads but nothing shows | `Add*` called after `Register` returned, or the class isn't public with a parameterless constructor |
| Tool tab says "The tool failed to create its view: ..." | `CreateView` threw; the message follows |
| Memory grows with every save, or old code still reacts | something from `Register` wasn't undone in `Unregister` |
| Crash after a native rebuild | an `Export` delegate cached across the reload |
| Two extensions conflict on a tool | tool ids must be unique across all extensions; they key the saved layout |

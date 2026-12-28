@page editor_manual_extensions_tools Tools, asset types and viewport tools

@tableofcontents

The things an extension can add to the editor's UI, one section each. Everything here
is registered from `IEditorExtension.Register` through the host, and removed
automatically when the extension unloads. Setting up the project and the extension
lifecycle are on @ref editor_manual_extensions.

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10, style=rounded];
  host [label="IEditorHost", shape=ellipse];
  host -> t [label="AddToastTool"];   t [label="Dock panel or window\n(Tools menu entry)"];
  host -> a [label="AddAssetType"];   a [label="Asset Browser type\n+ New menu entry"];
  host -> o [label="AddEditorOpener"];o [label="Double-click handler"];
  host -> v [label="AddTool"];        v [label="Viewport tool strip button"];
  host -> b [label="AddToolbarItem"]; b [label="Scene tab toolbar control"];
  host -> s [label="AddSettingsPanel"];s [label="Project Settings panel"];
  host -> bs [label="AddBuildStep"];bs [label="Step of a game build"];
}
@enddot

## Dock panels and windows: ToastTool

Derive from `ToastTool` and register with `host.AddToastTool(new MyTool())`. The
tool gets an entry in the **Tools** menu with its icon (a `Side` tool joins the
built-in panels above the separator, the others go at the end, below it), and
the user opens it from there or by double-clicking one of its assets.

| Member | Default | Meaning |
|---|---|---|
| `Id` | required | unique across every extension; keys the saved layout and the reload state |
| `Title` | required | tab title and Tools menu entry |
| `Icon` | `"Puzzle"` | a [Lucide](https://lucide.dev/icons/) icon name |
| `Placement` | `Toast` | `Toast` for the bottom drawer, `Side` for a side dock next to the Hierarchy and Inspector. Read once |
| `OpensInWindow` | false | open in its own window (1500×920) instead of the drawer |
| `OpenByDefault` | false | show it the first time it's added in a session |
| `AssetTypes` | empty | asset types it edits; double-clicking one calls `OpenAsset` |
| `CreateView()` | required | builds the content, once per load |
| `OpenAsset(asset)` | nothing | open this asset; **can come before `CreateView`** |
| `IsDirty`, `Save()`, `ConfirmClose()`, `Document` | clean | unsaved-work support, see below |
| `Autosavable` | null | an `IAutosavable` the autosave timer polls |
| `SaveState()` / `RestoreState(state)` | null | carry state over an extension reload |
| `Shown()` | | the tool became visible |
| `Hidden()` | | its own window closed (not called when a docked tab is merely hidden) |
| `Disposed()` | | the extension is unloading; let go of everything |

@image html editor_extensions_tool_placements.svg "Two extension tools open at once. (1) mafia-physics' Physics profiler, Placement Side, as a tab in the side dock next to the Inspector. (2) toast-input's Haptics Editor, the default Toast Engine placement, in the bottom drawer"

### The order things happen in

@htmlonly
<pre class="mermaid">
sequenceDiagram
  participant U as User
  participant E as Editor
  participant T as Your ToastTool
  E->>T: Register adds the tool
  U->>E: double-clicks a .thaptic
  E->>T: OpenAsset(asset)
  Note over T: view doesn't exist yet: buffer it
  E->>T: CreateView()
  Note over T: now open the buffered asset
  E->>T: Shown()
  Note over U,T: ... later, an extension rebuild ...
  E->>T: SaveState() then Disposed() (old instance)
  E->>T: CreateView() then RestoreState(state) (new instance)
</pre>
@endhtmlonly

The one that catches everybody: `OpenAsset` can arrive before `CreateView`,
because double-clicking an asset is what opens the tool in the first place.
toast-input's Haptics Editor handles it like this:

```cs
public override Control CreateView() {
    m_viewModel = new HapticsViewModel { Id = Id, Title = Title, CanPin = false, CanFloat = false };
    var view = new HapticsView { DataContext = m_viewModel };
    if (m_pending is { } pending) {     // an asset arrived first
        m_pending = null;
        OpenAsset(pending);
    }
    return view;
}

public override void OpenAsset(ToastAsset asset) {
    if (m_viewModel is null) { m_pending = asset; return; }
    if (asset.Definition is not BaseAsset definition) return;
    m_viewModel.OpenFile(asset.Uid, asset.VirtualPath, definition, asset.ContentSourcePath);
}
```

`ToastAsset` carries the uid, the virtual path (`assets://fx/rumble.thaptic`), the
type name, the type's `BaseAsset` as `Definition`, and `ContentSourcePath`. That
last one is set when the user chose **Recover** on an autosave: load the content
from there instead of the asset's file.

If `CreateView` throws, the tab shows "The tool failed to create its view:" and
the message. While the extension reloads, the tab shows "Reloading the tool...".

### Unsaved work

A tool that edits files should take part in the editor's save flow. Override:

- `IsDirty`: true when there are unsaved changes.
- `Document`: a `ToastDocument(path, uid)` for the file that's open, so it's named
  in the quit prompt's list.
- `Save()`: called by Save All and by the quit prompt.
- `ConfirmClose()`: called before the tool's window closes; ask the user and
  return false to keep it open.
- `Autosavable`: return your view model if it implements `IAutosavable`, and your
  work goes into `.toast/autosaves/` with everything else
  (@ref editor_manual_history).

Saving a lockable file should go through the same lock check as scenes. The
Haptics Editor does it all in about forty lines; read
`toast-input/editor/HapticsTool.cs` and `HapticsViewModel.cs`.

### Reload state

```cs
public override string? SaveState() =>
    m_viewModel is { CurrentPath.Length: > 0 } vm ? vm.CurrentUid + "|" + vm.CurrentPath : null;

public override void RestoreState(string? state) {
    if (state is null || m_viewModel is null) return;
    var split = state.IndexOf('|');
    if (split < 0) return;
    m_viewModel.OpenFile(state[..split], state[(split + 1)..], null!);
}
```

`RestoreState` runs after `CreateView`, so the view model exists. Check that the
asset still exists before reopening it: the user may have deleted it while you
were rebuilding.

### Building profiler-style panels

For panels that show live engine data (timings, counters, tables), the editor has
a small kit in `editor.Tools`. Make the view's root a `ToolView` and its view model
a `ToolViewModel`:

```cs
public sealed class MyPerfViewModel : ToolViewModel {
    protected override void OnActiveChanged(bool active) => s_native.Flag("my_perf_active", active);
    protected override async Task Refresh() {
        if (await s_native.JsonAsync<MySnapshot>("my_perf_snapshot") is not { } snap) return;
        Apply(snap);
        HasData = true;
    }
}
```

`Refresh` runs every 100 ms (override `RefreshEvery`) while the panel is on
screen, and stops when it's closed or its tab is hidden. `OnActiveChanged` is where
you switch collection on and off in the engine, so a closed profiler costs
nothing. Until `HasData` is true the panel shows `Message`, "Waiting for the
engine" by default. `UseSample` switches to made-up data so you can design the view
with the engine closed.

The kit's controls: `ToolTabs`, `Page`, `Heading`, `Rows`, `Stats`, `Table` with
sortable `Column`s, `StackedBar`, `Histogram`, `LinePlot` and `LevelText` (text
colored by a good/warn/bad `Level`). mafia-physics' Physics profiler and
mafia-voxels' Graphics profiler are built entirely from these.

## Asset types: BaseAsset

An asset type tells the editor how files of that type look in the browser, how a
new one is made, and what opens them. Derive from `BaseAsset` and register it with
`host.AddAssetType`. toast-input's:

```cs
public sealed class HapticAsset : BaseAsset {
    public override string Type => "haptic";              // matches the engine's type name
    public override string Extension => ".thaptic";
    public override string DisplayName => "Haptic Effect"; // New menu, Type= search
    public override string ChipText => "HAPTIC";           // the card's chip
    public override string ChipColor => "Yellow";
    public override LucideIconKind Icon => LucideIconKind.Vibrate;
    public override bool CanBeCreated => true;             // listed in New
    public override string Category => "Input";            // New menu submenu
    public override bool HasThumbnail => false;            // use the icon
    public override bool CanBeEdited => true;              // double-click opens
    public override string EditorTool => "HapticsEditor";
    public override string SchemaPath => "core://schemas/haptic.schema.json";
    public override Task CreateAsync(string path) { /* write a default file */ }
}
```

| Member | Notes |
|---|---|
| `Type` | lower snake case; must match the C++ asset loader's type name if there is one |
| `Extension`, `ExtraExtensions` | with the dot; two dots are fine (`.data.toml`) |
| `ChipColor` | a theme color: Red, Orange, Yellow, Green, Cyan, Blue, Magenta... |
| `EditorTool` | what opens it: `"GenericEditor"` (Data Editor), `"SchemaEditor"`, `"NodeEditor"`, or a name your extension claims |
| `SchemaPath` | a fixed schema for the Data Editor, or `""` |
| `CppTypeNames` | C++ class names that hold this type, to match reflected asset fields; defaults to the type in PascalCase |
| `CreateAsync(path)` | writes a new file; the default asks the engine for a default file, or writes an empty one. The browser writes the `.meta` |
| `GenerateThumbnail(path, uid)` | the default asks the engine to render one when `HasThumbnail` is true |

If the engine also declares the type (a C++ asset loader with the same name), the
two merge: the engine's values win, yours fill whatever it leaves empty, and your
`EditorTool`, `CreateAsync` and `GenerateThumbnail` are used.

### What opens an asset

When the user double-clicks an asset, the editor looks for, in order:

1. an opener registered with `host.AddEditorOpener(editorTool, open)` for the
   type's `EditorTool`;
2. a `ToastTool` that lists the type in `AssetTypes`, or whose `Id` is the
   `EditorTool`;
3. the built-in editors.

Openers are for assets that open in something other than a dock tool. mafia-voxels
opens detail textures in their own window:

```cs
host.AddEditorOpener("DetailTextureEditor", asset => DetailTextureEditorWindow.Open(asset.Uid));
```

## Viewport tools: ViewportTool

A viewport tool is a mode for the 3D viewport: a toggle button on the extension tool
strip at the left edge of the viewport that, while active, gets pointer and key input
before the camera and the gizmos do. At most one is active at a time.

@image html editor_extensions_viewport_strip.svg "Two extension viewport tools in the strip at the left edge of the viewport. (1) Paint, active, drawn in red because it sets no Accent. (2) Measure, inactive. (3) The control Paint's CreateOptions returned, shown while it is active. (4) The text from SetStatus, updated on every click"

```cs
sealed class PaintTool : ViewportTool {
    public override string Id => "paint";
    public override string Name => "Paint";      // the button's tooltip
    public override string Icon => "Brush";

    public override bool OnPointer(ViewportPointer p) {
        if (p.Kind != ViewportPointerKind.Pressed || !p.Left) return false;
        MyExtension.Host?.Log($"paint at {p.U:0.00}, {p.V:0.00}");
        return true;                              // consumed: no camera, no gizmo
    }
}
```

| Member | Default | Meaning |
|---|---|---|
| `Id` | required | unique |
| `Name` | required | tooltip |
| `Icon` | `"Wrench"` | Lucide name; an unknown name shows the first letter of `Name` |
| `Accent` | none | color of the button while active: `red`, `green`, `blue`, `orange` or `purple`. Empty means red |
| `Order` | 0 | position in the strip, lower first, then by name |
| `IsAvailable` | true | false hides the button; checked whenever the strip rebuilds |
| `CreateOptions()` | null | a control shown next to the strip while active, built on every activation |
| `Activated(context)` / `Deactivated()` | | the tool was picked, or another was, or its button clicked again, or the extension unloaded |
| `OnPointer(pointer)` | false | return true to consume |
| `OnKey(e)` | false | key input while the viewport has focus; true to consume |

`ViewportPointer` has `Kind` (`Pressed`, `Moved`, `Released`, `Wheel`), `X` and
`Y` in pixels, `U` and `V` from 0 to 1 across the viewport, `Width` and `Height`,
`Left`, `Right` and `Middle`, `Modifiers`, and `WheelDelta`.

The `IViewportToolContext` passed to `Activated` has `Deactivate()`, to turn the
tool off from inside (after a one-shot action, say).

`IViewportToolContext.SetStatus(text)` shows a line of text at the end of the
tool's options strip, for hints like "Click to place, Shift+click to remove"
or a running count. Call it from any thread; the strip updates on the UI
thread. Pass an empty string to clear it. There are no keyboard shortcuts for
extension viewport tools.

Turning a click into a ray, picking nodes or drawing gizmos needs the engine, so
real viewport tools usually pair this C# class with a C++ `IWorkspaceTool`
(@ref editor_extensions_cpp) and send the clicks across.

## Toolbar items

`host.AddToolbarItem(id, create, order)` puts a control on the toolbar of every
scene tab, after the built-in buttons. `create` is called once per toolbar, so each
tab gets its own instance. Lower `order` comes first; ties go by id. mafia-voxels
adds its render pass picker and debug windows toggle:

```cs
host.AddToolbarItem("renderer.passes", () => new RenderPassesButton(), -10);
host.AddToolbarItem("renderer.debug_windows", () => new DebugWindowsToggle());
```

@image html editor_extensions_toolbar_items.svg "mafia-voxels' render passes button and debug windows toggle, right after the built-in Lit button"

Keep them small: the toolbar is shared by every extension. An icon button with a
flyout, like mafia-voxels' render passes picker, is the house style.

## Controls next to Inspector fields

`host.AddFieldAccessory(id, create, order)` puts a small control to the right of
fields in the Inspector. `create` runs for every field on screen and for every
element of an array, so keep it quick and return `null` where you have nothing to
show. A row without accessories looks as it always did.

```cs
host.AddFieldAccessory("dice", field => {
	if (field.Kind != WidgetKind.Float || field.ReadOnly) return null;
	var button = new Button { Content = "?" };
	button.Click += (_, _) => Events.Send(new NodeChangeParam {
		Node = field.NodeUid, Parameter = field.ParameterName, Value = "4"
	});
	return button;
});
```

Script variables have `IsLua` set and take a `NodeChangeLuaParam` instead. Fields
of nodes inside a prefab instance get no accessories, since they can't be edited
there.

`host.AddFieldLock(locked)` makes fields read-only for as long as your predicate
returns true. Call `host.RefreshInspector()` when the answer changes. toast-animative
uses all three: a keyframe button on every field it can animate, and a lock on the
others while it records.

## Settings panels

`host.AddSettingsPanel(pageKey, create)` puts a control at the top of a Project
Settings page. The key is the settings group's name, like `renderer` for the
Rendering page. `create` runs each time the page is shown. mafia-voxels puts its
lighting bake controls on Rendering:

```cs
host.AddSettingsPanel("renderer", () => new BakingPanel());
```

@image html editor_extensions_settings_panel.svg "The Rendering page with mafia-voxels' Baking panel (1) on top: two buttons that bake reflection probes and irradiance volumes. The normal setting cards (2) follow it"

If `create` throws, the panel is skipped and a warning is logged. For plain values
you don't need a panel at all: declare a setting in C++ and it gets a row
automatically (@ref manual_settings).

## Build steps

`host.AddBuildStep(name, run)` adds a step at the end of **Build project**, after
`game.db` is written. By then the output folder holds the game exactly as it
ships, so it's the place to change or check a file. The name shows in the build
window next to the editor's own steps.

```cs
host.AddBuildStep("write the version", async build => {
	await File.WriteAllTextAsync(Path.Combine(build.OutputDir, "version.txt"), "1.2.0");
	build.Log(build.Release ? "  release" : "  development");
});
```

`GameBuild` has three members: `OutputDir`, `Release` (false for a development
build) and `Log`, which writes a line in the window. An exception stops the build
and shows its message. toast-steamworks uses a step to turn on DRM.

## Using the editor's controls

The controls the Inspector uses are public, in `editor.Components.Elements`, so
your tools can look like the rest of the editor:

| Control | Edits |
|---|---|
| `BoolBox`, `StringBox` | booleans, text |
| `DragFloatBox`, `DragIntBox` | numbers you can scrub; `Decimals`, `CoarseStep`, `FineStep` |
| `DragVec2Box`, `DragVec3Box`, `DragVec4Box` | vectors |
| `SliderBox` | a bounded number: `Minimum`, `Maximum`, `IsInteger`, `Unit` |
| `Color3Box`, `Color4Box` | colors |
| `EnumBox` | one of `Options` |
| `AssetBox` | an asset uid, filtered by `AssetType`; accepts drops from the browser |
| `NodeBox` | a node reference |
| `LayerTagBox` | physics layer masks |
| `ArrayBox` | lists with add, remove and reorder |
| `LabelValueRow` | a label and a value laid out like an Inspector row |

The Lucide icons come from the `Lucide.Avalonia` package (`LucideIcon` control,
`LucideIconKind` enum).

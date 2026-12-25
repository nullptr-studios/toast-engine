@page editor_extensions_reference Editor extension API reference

@tableofcontents

Every type an extension touches, member by member, on both sides of the editor. The other extension pages explain how to use
them with real examples. This one is for when you know what you want and need the exact name, the default or the
thread. The C# types live in `toast-editor/app/Extensions/EditorExtension.cs` (plus `BaseAsset` in `app/Assets/Types/` and
`IAutosavable` in `app/Workspace/AutosaveService.cs`). The C++ ones are in `toast-editor/include/editor/`.

Everything on the C# side runs on Avalonia's UI thread unless a row says otherwise. Everything on the C++ side runs
on the engine tick thread, which in the editor is a separate thread from the UI.

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10, style=rounded]; edge [fontname=Helvetica, fontsize=9];
  subgraph cluster_cs { label="C# extension (UI thread)"; fontname=Helvetica; fontsize=10; style=dashed;
    P [label="IEditorExtension\n(your class)", style="rounded,filled", fillcolor="#e8eef7"];
    H [label="IEditorHost"];
    TT [label="ToastTool"]; VT [label="ViewportTool"]; BA [label="BaseAsset"];
    DS [label="IDynamicSchema"]; TI [label="ToolbarItem"]; SP [label="SettingsPanel"];
    AC [label="editor action\nFunc<HierarchyElement, Task>"];
    OP [label="opener\nAction<ToastAsset>"]; FA [label="Inspector field control"];
  }
  subgraph cluster_cpp { label="C++ (engine tick thread)"; fontname=Helvetica; fontsize=10; style=dashed;
    WH [label="IWorkspaceHost\nservice editor.workspace_host"];
    W [label="IWorkspace"]; WT [label="IWorkspaceTool"]; V [label="IViewport\nservice editor.viewport"];
    C [label="CameraView"];
  }
  P -> H [label="Register(host)"];
  H -> TT [label="AddToastTool"]; H -> VT [label="AddTool"]; H -> BA [label="AddAssetType"];
  H -> DS [label="AddDynamicSchema"]; H -> TI [label="AddToolbarItem"]; H -> SP [label="AddSettingsPanel"];
  H -> FA [label="AddFieldAccessory"];
  H -> AC [label="AddEditorAction"]; H -> OP [label="AddEditorOpener"];
  H -> WH [label="Export<T>() / OnTickThread()\n(through your native module)", style=dashed];
  WH -> W [label="active(), find()"]; WH -> WT [label="registerTool"];
  W -> C [label="mouseRay()"]; V -> C [label="setCameraOverride\nactiveCamera"];
}
@enddot

## IEditorExtension

The entry point. The editor creates one instance of the first public, non-abstract class in your assembly that
implements it.

| Member | Default | When it runs | Notes |
|---|---|---|---|
| `void Register(IEditorHost host)` | (required) | Right after the assembly loads, after the previous generation was unregistered | Add everything here. An exception fails the load and shows on the Extensions page |
| `void Unregister()` | empty | Before the assembly unloads | Undo what you did outside the host: statics, timers, handlers on editor singletons. Exceptions are logged and ignored |

## IEditorHost

Your view of the editor, valid from `Register` until `Unregister`. Everything added with an `Add*` method belongs to
your extension and is removed for you when it unloads.

| Member | Returns | Notes |
|---|---|---|
| `ExtensionId` | `string` | The manifest id, e.g. `com.toast.input` |
| `ProjectPath` | `string` | The open project's folder, `""` when none |
| `ExtensionFolder` | `string` | Your extension's source folder, the one holding `editor/` |
| `AddTool(ViewportTool tool)` | | A button on the viewport tool strip. One instance per load |
| `AddToastTool(ToastTool tool)` | | A dock panel, drawer tab or window |
| `AddAssetType(BaseAsset type)` | | An asset type for the browser, the New menu and pickers. Merges with a C++ loader of the same type name into a `ReflectedAsset`: the engine's values win, yours fill the gaps, and your `EditorTool`, `CreateAsync` and `GenerateThumbnail` are used |
| `AddEditorOpener(string editorTool, Action<ToastAsset> open)` | | Claims double-clicks on assets whose `BaseAsset.EditorTool` is `editorTool`. Checked before `ToastTool.AssetTypes` |
| `AddDynamicSchema(IDynamicSchema schema)` | | A Data Editor form built at runtime |
| `AddEditorAction(string id, Func<HierarchyElement, Task> action)` | | Handles a node class's action button. Built-in ids win over yours. Awaited, exceptions logged |
| `AddToolbarItem(string id, Func<Control> create, int order = 0)` | | A control on every scene tab's toolbar. `create` runs once per toolbar. Lower `order` first, ties by id |
| `AddFieldAccessory(string id, Func<IInspectorField, Control?> create, int order = 0)` | | A small control to the right of Inspector fields and array elements. `create` runs per field and returns `null` for the ones it has nothing for. Lower `order` first, ties by id |
| `AddFieldLock(Func<IInspectorField, bool> locked)` | | Inspector fields are read-only while `locked` returns true. A locked array can't be resized or reordered; its elements are asked about one by one |
| `RefreshInspector()` | | Asks every accessory factory and lock again. Any thread |
| `AddAssetCompatibility(string slotType, string acceptedType)` | | Asset fields of `slotType` also accept `acceptedType`, in drag and drop and the picker |
| `AddSettingsPanel(string pageKey, Func<Control> create)` | | A panel at the top of a Project Settings page. `create` runs every time the page is shown |
| `AddBuildStep(string name, Func<GameBuild, Task> run)` | | Runs after the last step of a game build. `GameBuild` has `OutputDir`, `Release` and `Log`. An exception fails the build |
| `Export<TDelegate>(string function, string? extensionId = null)` | `TDelegate?` | Binds a C export of your native module, or another extension's. `null` when the module or export isn't there. Look it up per call: a native hot reload frees the old module |
| `OnTickThread<T>(Func<T> work)` | `T` | Runs `work` on the engine tick thread and blocks until it's done |
| `Log(string message)` / `LogWarning(string message)` | | Writes to the editor log, prefixed with `[<extension id>]` |

\warning Tools, toolbar items and settings panels are announced once, right after `Register` returns. Adding one later
stores it, but nothing shows until the next load.

## IInspectorField

What `AddFieldAccessory` and `AddFieldLock` get: a field of the inspected node, or one element of an array field. UI
thread only. It works until the control leaves the Inspector.

| Member | Type | Notes |
|---|---|---|
| `NodeUid` | `string` | The inspected node, the primary one when several are selected |
| `ParameterName` | `string` | Reflected field name, or `<script index>:<path>` for a script variable. An element has its array's |
| `Label` | `string` | The name in the Inspector |
| `IsLua` | `bool` | A script variable |
| `ReadOnly` | `bool` | Declared read-only. Locks don't change it |
| `Kind` | `WidgetKind` | The widget; the element's own for an element, `Array` for a whole array |
| `ElementIndex` | `int?` | Place in the array, `null` for a whole field |
| `Value` | `string` | Engine text, like `1 0.5 0`. Rotations are Euler degrees |
| `HasAttribute(string name)` | `bool` | Whether the C++ field has a reflection attribute. Always false for script variables |
| `ValueChanged` | `event Action` | The value changed, from either side. A whole array only raises it when items come or go |

## ToastTool

A panel. Subclass it and pass an instance to `AddToastTool`.

| Member | Default | Called or read | Notes |
|---|---|---|---|
| `string Id` | (required) | When added | Unique across every extension. It keys the saved layout, so changing it loses the user's placement |
| `string Title` | (required) | When added | Tab title and Tools menu entry |
| `string Icon` | `"Puzzle"` | When added | [Lucide](https://lucide.dev/icons/) icon name for the Tools menu |
| `ToolPlacement Placement` | `Toast` | Once, when added | `Toast` (the bottom drawer) or `Side` (a side dock) |
| `bool OpenByDefault` | `false` | First time it's added in a session | Show the panel without the user asking |
| `IReadOnlyList<string> AssetTypes` | empty | On double-click in the browser | Asset types this tool edits |
| `bool OpensInWindow` | `false` | When shown | A drawer tool that opens in its own `ExtensionToolWindow` instead |
| `Control CreateView()` | (required) | Once per load | An exception shows "The tool failed to create its view" in the placeholder |
| `void OpenAsset(ToastAsset asset)` | empty | On double-click of a matching asset | Can arrive before `CreateView()`; buffer it |
| `ToastDocument? Document` | `null` | By the unsaved-changes list | The file you have open |
| `IAutosavable? Autosavable` | `null` | Polled by the autosave timer | `null` for no autosave |
| `bool IsDirty` | `false` | Before close, save all, quit | |
| `Task<bool> ConfirmClose()` | `true` | Before the tool's own window closes | Return `false` to keep it open |
| `Task Save()` | completed | Save all, the quit prompt | |
| `string? SaveState()` | `null` | Before an extension rebuild | Any string |
| `void RestoreState(string? state)` | empty | After a rebuild, after `CreateView()` | The view exists by now |
| `void Shown()` | empty | The tool became visible | |
| `void Hidden()` | empty | Its own window closed | Not called when a docked tool is merely hidden |
| `void Disposed()` | empty | The extension is unloading | Exceptions are logged |

| `ToolPlacement` | Where |
|---|---|
| `Toast` | The bottom drawer, as a tab next to the Asset Browser and Logs. Or its own window with `OpensInWindow` |
| `Side` | A side dock of the main window, next to the Hierarchy and Inspector |

### The types a tool is handed

| Type | Members | Notes |
|---|---|---|
| `ToastAsset` (record struct) | `Uid`, `VirtualPath` (`assets://...`), `Type`, `ContentSourcePath`, `Definition` | `ContentSourcePath` is an autosave file to load instead of the asset when the user chose to recover one, else `null`. `Definition` is the type's `BaseAsset` |
| `ToastDocument` (record struct) | `Path`, `Uid` | What the unsaved-changes list shows |
| `IAutosavable` | `bool IsAutosaveDirty`, `string? AutosaveFileName`, `Task WriteAutosaveAsync(string virtualPath)` | The file name lands in `cache://autosaves/`; `null` skips this source. Autosave settings are `editor.autosave.enabled` (default on) and `editor.autosave.interval_seconds` (default 60, clamped to 10 to 3600) |

### The editor's side of a tool

You don't create these, but you'll see them in stack traces and in the editor's code.

| Type | What it is |
|---|---|
| `ExtensionToastDockable` | The dock placeholder for one tool id. It lives for the whole session, so the layout survives rebuilds. `Attach(tool)` builds the new view, `Detach(message)` shows a message such as "Reloading the tool..." |
| `ExtensionToastHost` | The control that shows a dockable's view and follows it when the view changes. A control can only have one parent, so it takes the view from another host when needed |
| `ExtensionToolWindow` | The window for tools with `OpensInWindow`. One per tool, 1500 by 920 (at least 960 by 560), centered on the main window. Closing it asks `ConfirmClose()` when the tool is dirty. Static helpers: `ShowFor(dockable, owner)`, `CloseFor(dockable)`, `IsOpenFor(dockable)` |

## ViewportTool

A mode for the 3D viewport, shown as a toggle on the strip at the viewport's left edge. Only one is active at a time,
across every tab. While it's active it gets input before the camera and the gizmo.

| Member | Default | Notes |
|---|---|---|
| `string Id` | (required) | Unique |
| `string Name` | (required) | Tooltip |
| `string Icon` | `"Wrench"` | Lucide name, case-insensitive. An unknown name shows the first letter of `Name` |
| `string Accent` | `""` | Style class that colors the button while it is active: `red`, `green`, `blue`, `orange` or `purple`. Empty gets `red` |
| `int Order` | `0` | Lower first, ties by name |
| `bool IsAvailable` | `true` | Checked whenever the strip rebuilds; `false` hides the button. An exception counts as `false` |
| `Control? CreateOptions()` | `null` | Called on every activation; the control sits next to the strip |
| `void Activated(IViewportToolContext context)` | empty | Keep the context to talk back |
| `void Deactivated()` | empty | Another tool was picked, the button was clicked again, or the extension unloaded |
| `bool OnPointer(ViewportPointer pointer)` | `false` | Return `true` to keep the camera and gizmo from seeing it |
| `bool OnKey(KeyEventArgs e)` | `false` | Only while the viewport has focus. `true` consumes it |

| `IViewportToolContext` | Does |
|---|---|
| `Deactivate()` | Turns the tool off, as if its button was clicked |
| `SetStatus(string? message)` | Sets the status text at the end of the options row, next to the strip; `null` clears it. It's cleared on every tool switch |

`ViewportPointer` is a record struct with these fields:

| Field | Type | Meaning |
|---|---|---|
| `Kind` | `ViewportPointerKind` | `Pressed`, `Moved`, `Released` or `Wheel` |
| `X`, `Y` | `double` | Pixels from the viewport's top-left corner |
| `U`, `V` | `double` | `X / Width` and `Y / Height`, 0 to 1 |
| `Width`, `Height` | `double` | Viewport size in pixels |
| `Left`, `Right`, `Middle` | `bool` | Buttons held. `Left` is also true on the `Released` event of the left button |
| `Modifiers` | `KeyModifiers` | Avalonia's modifier flags |
| `WheelDelta` | `double` | For `Wheel` events, 0 otherwise |

`ViewportToolHost` is the static class that routes input: `Active` (the current tool), `ActiveChanged`, `Status`,
`StatusChanged` and `Activate(tool)` (pass `null` to turn every tool off). `ViewportToolStrip` is the control that
draws the buttons, 30 by 30 each with a 16 px icon.

@image html editor_extensions_ref_strip.svg "The strip close up. (1) The active tool, a 30 by 30 toggle with a 16 px Lucide icon. (2) An inactive one. (3) The options control. (4) The status text, at the end of the same row"

## BaseAsset

An asset type. Pass an instance to `AddAssetType`.

| Member | Default | Notes |
|---|---|---|
| `string Type` | (required) | Lower snake case, e.g. `material`. Must match the engine's type name to merge with a C++ loader |
| `string Extension` | (required) | With the dot. Two dots are fine (`.data.toml`) |
| `IReadOnlyList<string> ExtraExtensions` | empty | Other extensions of the same type, e.g. `.jpg` next to `.png` |
| `IEnumerable<string> AllExtensions` | | `Extension` then `ExtraExtensions`; not overridable |
| `string DisplayName` | (required) | Menu name, e.g. "Material" |
| `string ChipText` | (required) | Short card chip, e.g. "MAT" |
| `string ChipColor` | (required) | Theme brush key, e.g. "Orange" |
| `LucideIconKind Icon` | (required) | Card icon when there's no thumbnail |
| `bool CanBeCreated` | (required) | Listed in the New menu |
| `string Category` | (required) | New menu submenu, e.g. "Rendering" |
| `bool HasThumbnail` | (required) | Cards show a generated thumbnail |
| `bool CanBeEdited` | (required) | Double-click opens an editor |
| `string EditorTool` | (required) | `"GenericEditor"` (Data Editor), `"SchemaEditor"`, `"NodeEditor"` (a scene tab), or a name an extension claims |
| `string SchemaPath` | (required) | JSON schema for the Data Editor as a virtual path, or `""` |
| `IReadOnlyList<string> CppTypeNames` | PascalCase of `Type` | C++ class names that hold this type, for matching reflected asset fields. `voxel_model` becomes `VoxelModel` |
| `void GenerateThumbnail(string realPath, string uid)` | asks the engine | Only when `HasThumbnail` |
| `Task CreateAsync(string path)` | asks the engine, else writes an empty file | The browser writes the `.meta` afterwards |

`Uid` and `Meta` are also on the class. They're leftovers from an older design and unused on type definitions.

## IDynamicSchema

Builds the Data Editor's form at runtime, for asset types whose fields depend on their own values (a material whose
parameters come from the shader it picks).

| Member | Notes |
|---|---|
| `IReadOnlyList<string> AssetTypes` | Types this provider handles |
| `string Label(string assetType)` | Shown in the editor header |
| `string Build(string assetType, TomlTable values)` | Returns JSON schema text for the current values |
| `string TriggerField(string assetType)` | The field whose change rebuilds the schema |
| `TomlTable? ToSave(string assetType, TomlTable values)` | Rewrite values before saving; `null` (the default) saves them as they are |

## Small records and the action target

| Type | Members |
|---|---|
| `ToolbarItem` | `ExtensionId`, `Id`, `Create`, `Order` |
| `SettingsPanel` | `ExtensionId`, `PageKey`, `Create` |
| `HierarchyElement` (what an editor action gets) | `Uid`, `Name`, `Type`, `Enabled`, `IsRoot`, `IsPrefab`, `PrefabUid`, `IsInsidePrefab`, `Parent`, `Children`, `Color` |

## The extension manager

`EditorExtensionManager.Instance` owns every extension. You don't need it from an extension, but its state is what the Extensions
page shows, and the events are handy for tools that list other tools.

| Member | Notes |
|---|---|
| `ExtensionStatus? StatusOf(string extensionId)` | `ExtensionId`, `State`, `Message` (first error line), `Generation` (build number), `ToolCount` |
| `ExtensionState` | `Building`, `Loaded`, `Failed` |
| `ViewportTools`, `ToastTools`, `ToolbarItems` | Everything every extension registered |
| `ViewportToolAdded`, `ViewportToolRemoved`, `ToastToolAdded`, `ToastToolRemoving`, `StatusChanged`, `ExtensionPointsChanged` | Events |
| `Accepts(slot, type)`, `AcceptedBy(slot)` | Asset compatibility lookups |
| `SettingsPanelsFor(pageKey)`, `OpenerFor(editorTool)`, `DynamicSchemaFor(type)`, `ActionFor(id)`, `ToastToolFor(assetType)` | The other registries |
| `ReloadAsync(id)`, `RebuildLoadedAsync(ids)`, `Unload(id)`, `UnloadAll()`, `Refresh()` | What the Extensions page and F7 call |
| `NativeHotReload` | Default `true`: rebuild native code of local extensions on save (@ref editor_manual_settings_extensions) |

Builds go to `<project>/.toast/cache/editor_extensions/<id>/<n>/` as `<csproj name>.g<n>.dll`, a new folder and name
per build so the new DLL never fights the old one. Each extension gets a collectible `AssemblyLoadContext`. A file
watcher on `editor/` rebuilds 600 ms after the last change to a `.cs`, `.axaml` or `.csproj`.

`NativeExports.Find<TDelegate>(extensionId, function)` is what `IEditorHost.Export` calls. It looks in the library
named after the extension id with `.` and `-` turned into `_` (`com.toast.input` is `com_toast_input`).

## The build properties

`EditorExtension.props`, which your `.csproj` imports, reads these:

| Property | Set by | Effect |
|---|---|---|
| `ToastEditorDir` | The editor, or `TOAST_EDITOR_SDK` (the editor sets it when it starts) | Where `editor.dll` and the props live (`<editor>/sdk/editor/`) |
| `ToastEditorLoad` | The editor (`true`) | A library build: editor and host packages are compile-only |
| `ToastEditorPreview` | Derived: `true` whenever `ToastEditorLoad` isn't | Your IDE's build: a `WinExe` whose Run starts `editor.exe`, with the editor theme for the XAML previewer |
| `ToastExt_<id>` | The editor, one per extension | That extension's source folder, so your project can compile another extension's sources |

The IDE build links `PreviewHost.cs` from the SDK as its entry point. That little program finds `editor.exe` (stored
in the `ToastEditorExe` assembly metadata), starts it with your arguments and waits. Debugging it doesn't debug the
editor: attach to `editor.exe`, or turn on child process debugging. @ref editor_manual_extensions shows the full
`.csproj`.

## C++: IWorkspaceHost

Get it with `toast::services::get<editor::IWorkspaceHost>()` (service name `editor.workspace_host`). It's `nullptr`
outside the editor. The editor provides it in its extension's `init` and withdraws it on unload, so it can show up
after your extension loads and disappear and come back on a hot reload: look it up every frame and compare `instance()`
to know when to register again. The register and unregister calls are thread-safe; `active()` and `find()` belong on
the tick thread. @ref editor_extensions_cpp has the walkthrough.

| Member | Notes |
|---|---|
| `u64 instance()` | Changes every time the editor creates its host |
| `IWorkspace* active()` | The focused tab, or `nullptr` |
| `IWorkspace* find(u64 handle)` | An open workspace by handle |
| `void registerTool(IWorkspaceTool*)` / `unregisterTool(...)` | Registering the same pointer twice does nothing |
| `u64 registerPreviewTicker(PreviewTicker)` | `std::function<bool(Node&)>`, called once per node every frame for the active edit tab (and a level drawn behind it by Show Others). Return `true` if you ticked the node; the remaining tickers skip it. Children are visited either way |
| `u64 registerPlayHook(PlayHook)` | `std::function<void()>`, once per play-in-editor frame after `earlyTick`, while the session isn't paused |
| `void unregister(u64 id)` | Removes a ticker or a hook |
| `void setRulerSnapStep(float step)` | Spacing of the ruler's tick marks (mafia-voxels sets it to its voxel size) |

## C++: ICaptureHooks

In `editor/capture_hooks.hpp`, service name `editor.capture_hooks`. It comes and goes with `IWorkspaceHost`, and is
`nullptr` in an editor from before it existed, so check it.

| Member | Notes |
|---|---|
| `u64 registerCaptureHook(CaptureHook)` | `std::function<void(IWorkspace&, CapturePhase)>`, called with `before` and `after` around everything that reads a scene to keep it: save, autosave, undo steps, Play, copy, duplicate, promote, prefab reload. Pairs never nest for one workspace |
| `void unregisterCaptureHook(u64 id)` | Removes a hook |

## C++: IWorkspace

One open tab as an extension sees it.

| Member | Notes |
|---|---|
| `handle()` | The id the app uses for the tab |
| `owner()` | The `INodeOwner` behind it |
| `root()`, `focused()` | Root node, selected node |
| `select(node)` | Selects and tells the app; Hierarchy and Inspector follow |
| `find(uid)` | A node of this workspace by UID |
| `mouse()`, `mouseRay(mouse)` | Last mouse position in viewport pixels from the top-left, and a world ray through a pixel (empty when no renderer provides a viewport or it has no size yet) |
| `translateSnap()` | The toolbar's move snap step in meters, 0 when move snapping is off |
| `record(HistoryEntry, mutation)` | Runs `mutation` as one undo step |
| `createNode(parent, type)` | A registered type under `parent`, initialized and enabled |
| `allocateNode(type)` | A node owned by the workspace but in no tree |
| `duplicateNode(source, parent, after_source)` | Deep copy with fresh UIDs and a unique name |
| `retypeNode(target, type, keep_fields)` | Same place, new type |
| `promoteNode(target, path)` | Saves a subtree as a prefab and replaces it with an instance |
| `reparent(node, parent, index)`, `detach(node)` | Move, or take out without destroying |
| `destroyTree(root)` | Runs disable, end and destroy, then frees |
| `uniqueChildName(parent, base)` | `base`, or `base` with a number, unused among `parent`'s children |
| `refreshHierarchy()` | Pushes the tree to the Hierarchy panel again |

`HistoryEntry` labels an undo step: `operation` (a `HistoryOperation`, default `change_value`), `node` (a UID; leave
it empty when creating and the editor uses the first node that appeared), `node_name`, `subject` (a short label like
"Volume resized"), `previous_value` and `current_value`. Only `operation` and `subject` matter to the undo itself; the
rest is shown in the History panel. Tree edits through `IWorkspace` aren't undoable unless they're inside `record()`. The operations are:

| `HistoryOperation` | Value | | `HistoryOperation` | Value |
|---|---|---|---|---|
| `initial` | 0 | | `reparent` | 7 |
| `create` | 1 | | `retype` | 8 |
| `remove` | 2 | | `duplicate` | 9 |
| `rename` | 3 | | `spawn_prefab` | 10 |
| `enable` | 4 | | `paste` | 11 |
| `change_value` | 5 | | `promote` | 12 |
| `move` | 6 | | `call_function` | 13 |
| | | | `cherry_pick` | 14 |
| | | | `merge` | 15 |

Pick `change_value` unless one of the others really describes your change. The editor creates `initial` itself.

## C++: IWorkspaceTool

A viewport tool in C++, fed before the transform gizmo. Every method has a default.

| Member | Default | Notes |
|---|---|---|
| `hovering(ws)` | `false` | `true` claims mouse moves instead of the gizmo hover |
| `busy(ws)` | `false` | Mid-gesture |
| `mouseMove(ws)` | | While `hovering()`; read the position from `ws.mouse()` |
| `mouseButton(ws, button, pressed, mods)` | `false` | `true` consumes the click |
| `key(ws, key, action)` | | Every key while the workspace is active. Can't consume |
| `cancel(ws)` | | Drop the gesture; called right before `closing()` |
| `tick(ws)` | | Once per frame for the active workspace, after the camera moves. Draw overlays here |
| `picksNodes(ws)` | `true` | `false` stops clicks from selecting |
| `closing(ws)` | | The workspace is about to go; free what you hold of it |

## C++: IViewport and CameraView

What a renderer provides so the editor can show its picture (service name `editor.viewport`). @ref editor_extensions_cpp
and @ref tutorial_renderer_editor explain how to implement it.

| Member | Notes |
|---|---|
| `setOwner(owner)` | Draw only this owner's nodes |
| `setSecondaryOwner(owner, transform, hidden)`, `secondaryOwner()` | Show Others: a second owner drawn behind, offset, with one node hidden |
| `setOutlined(rids)` | Selection outlines this frame |
| `setGameView(bool)` | Editor camera or the game's own |
| `setDebugDrawEnabled(bool)` | `toast::debug` shapes on or off |
| `setCameraOverride(const CameraView*)`, `activeCamera()` | Draw from this camera; the camera the last frame used |
| `size()`, `resize(w, h)` | Viewport size in pixels |
| `getFrame(dst, capacity, out)`, `requestReadback()` | The CPU readback path |
| `enableShared(luid, uuid)`, `disableShared()`, `getSharedFrame(out)`, `exportSharedSlot(...)`, `holdSharedSlot(...)`, `releaseSharedSlot(...)` | The shared-texture ring |
| `setWindowState(focused, minimized)` | So a renderer can throttle when the editor is in the background |
| `debugViews()`, `setDebugView(id)` | The View mode menu. Each `DebugView` has `id`, `name`, `group` (submenu) and `tooltip` |

| `CameraView` field | Default |
|---|---|
| `position` | origin |
| `rotation` | identity, looking down +Y with +Z up |
| `fov` | 75 (vertical, degrees) |
| `near_plane` | 0.01 m |
| `far_plane` | 5000 m |

Free functions next to it: `forward(cam)`, `up(cam)`, `view(cam)`, `projection(cam, aspect)` (right-handed, depth 0
to 1, reversed so near is 1) and `screenPointToRay(cam, pixel, size)`, which returns a `Ray` with `origin` and a unit
`direction`.

Back to @ref editor_manual_extensions.

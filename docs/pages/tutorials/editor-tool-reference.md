@page tutorial_editor_tool_reference Extension API at a glance

@tableofcontents

A lookup table for @ref tutorial_editor_tool, with every member of the extension types
the tutorial touches, with its default and when the editor reads or calls it.
The full prose reference, including viewport tools and the preview host, is
@ref editor_manual_extensions. The source of truth is
`toast-editor/app/Extensions/EditorExtension.cs`.

## IEditorExtension

| Member | When it runs | Notes |
|---|---|---|
| `Register(IEditorHost host)` | On the UI thread, right after the assembly loads and after the previous generation was unregistered | Add everything here. An exception fails the load; the message shows on the extension's card in Project settings > Extensions. |
| `Unregister()` | Before the assembly unloads | Optional (it has a default body). Undo what you did *outside* the host: statics, timers, handlers on editor singletons. Things added through `host.Add*` are removed for you. |

The editor creates one instance of the first public non-abstract class that
implements the interface. Keep the `host` in a static if other classes need
it, and clear the static in `Unregister`, or the old generation can't unload.

## IEditorHost

| Member | What it gives you |
|---|---|
| `ExtensionId` | The manifest `id`, like `com.toast.docs.census`. |
| `ProjectPath` | The open project's folder, or `""`. |
| `ExtensionFolder` | The extension's source folder, the one holding `editor/`. Load files you ship with the extension from here. |
| `AddToastTool(tool)` | A dockable panel; see the next table. |
| `AddTool(tool)` | A button on the viewport tool strip (`ViewportTool`): pointer and key input over the viewport, an options panel, a status line. |
| `AddAssetType(type)` | An asset type for the browser, the New menu and pickers. Merges with a C++ asset loader of the same name. |
| `AddEditorOpener(editorTool, open)` | Opens assets whose `BaseAsset.EditorTool` matches, when they open in something other than a `ToastTool`. Checked before `ToastTool.AssetTypes`. |
| `AddDynamicSchema(schema)` | A JSON schema built at runtime for the generic data editor. |
| `AddEditorAction(id, action)` | Runs when the user clicks an action button a node class declares in its reflection. Built-in ids win. |
| `AddToolbarItem(id, create, order)` | A control on every workspace toolbar. The factory runs once per toolbar. |
| `AddAssetCompatibility(slot, accepted)` | Lets asset fields of type `slot` also accept `accepted`. |
| `AddSettingsPanel(pageKey, create)` | A panel at the top of a project settings page, usually keyed by a settings group name. |
| `AddBuildStep(name, run)` | A step at the end of every game build, to change or check the files that ship. |
| `Export<TDelegate>(function, extensionId)` | A delegate for a C export of your native module (or another extension's). Null when it isn't there. Look it up per call. |
| `OnTickThread<T>(work)` | Runs `work` on the engine's tick thread and waits. |
| `Log(message)`, `LogWarning(message)` | Writes to the editor log, prefixed with your extension id. |

\warning Tools, toolbar items and settings panels are announced once, right
after `Register` returns. Adding one later stores it but nothing shows it.

## ToastTool

| Member | Default | Read or called |
|---|---|---|
| `Id` | required | Once. Keys the saved layout; keep it stable and unique across all extensions. |
| `Title` | required | Once. Tab text and Tools menu entry. |
| `Icon` | `"Puzzle"` | Once. A Lucide icon name. |
| `Placement` | `ToolPlacement.Toast` | Once. `Toast` is the bottom drawer, `Side` a side dock beside the hierarchy and inspector. |
| `OpenByDefault` | `false` | The first time the tool is added in a session. |
| `AssetTypes` | `[]` | When an asset is double-clicked. Listing a type makes the tool its editor. |
| `CreateView()` | required | Once per load, on the UI thread. An exception shows "The tool failed to create its view" in the panel. |
| `OpenAsset(asset)` | no-op | On double-click. Can arrive before `CreateView`, so buffer it. |
| `OpensInWindow` | `false` | When shown. A drawer tool that opens in its own 1500 by 920 window instead. |
| `Document` | `null` | By the unsaved-changes list. |
| `Autosavable` | `null` | Polled by the autosave timer. |
| `IsDirty` | `false` | By "save all" and the quit prompt. |
| `ConfirmClose()` | `true` | Before the tool's own window closes. |
| `Save()` | completed task | From "save all" and the quit prompt. |
| `SaveState()` | `null` | Before an extension rebuild unloads the tool. |
| `RestoreState(state)` | no-op | On the new instance, after `CreateView`. |
| `Shown()` | no-op | When the tool becomes visible. |
| `Hidden()` | no-op | When the tool's own window closes (not when a docked tab is merely hidden). |
| `Disposed()` | no-op | When the extension unloads. Release native subscriptions here. |

## Engine messaging from C#

| Call | Thread of the handler | Use it for |
|---|---|---|
| `Events.Send(message)` | (no handler) | Fire a proto event into the engine. Returns `0`, `-1` (nothing registered that name) or `-2` (parse failed). |
| `listener.Subscribe<T>(Action<T>)` | Engine tick thread | Handlers that only call engine functions. |
| `listener.Subscribe<T>(Func<T, bool>)` | Engine tick thread | Same, and returning `true` consumes the event so lower-priority listeners don't see it. |
| `listener.SubscribeOnUiThread<T>(Action<T>)` | Avalonia UI thread | Anything that touches controls or bound collections. |
| `listener.Unsubscribe<T>()` | | Drops every handler this listener has for `T`. |
| `listener.Dispose()` | | Drops all of them. Call it from `ToastTool.Disposed`. |

A listener holds one subscription per message type: subscribing again
replaces the earlier handler. Subscribing silently does nothing while the C++
module that registered the type isn't loaded.

Both `Events` and `Listener` live in the `editor.Engine` namespace. The
generated message classes live in the namespace protoc derives from the
`.proto` package: `proto.events` becomes `Proto.Events`.

## Where to look

| To see | Read |
|---|---|
| How extensions are found, built and unloaded | `toast-editor/app/Extensions/EditorExtensionManager.cs` |
| What `EditorExtension.props` sets | `<editor>/sdk/editor/EditorExtension.props` |
| The C++ side of proto events | `engine/src/toast/events/proto_event.hpp` |
| A complete extension with assets and settings | `toast-input/editor/` |
| Live graphs from engine data | `mafia-physics/editor/PhysicsPerfTool.cs` |

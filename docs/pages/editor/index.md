@page editor_manual The editor

The Toast Editor is two programs sharing one process. The window you click on
is a C# app built with [Avalonia](https://docs.avaloniaui.net/). The scene in
the viewport lives in the engine, along with the node tree and every undo
snapshot. The app loads the engine as a native library and ticks it on its own
thread.
A small C++ extension in the editor repo (`src/editor`) sits between them: it
owns the open scenes and tells your renderer what to draw.

That split explains most of what you'll notice. The hierarchy and inspector are
views of engine state streamed over proto events, so they lag the engine by a
frame or so. The viewport is blank until some extension provides a renderer.
Almost everything the editor can do, an extension can do too, because the built-in
panels use the same events.

@image html editor_manual_overview.svg "The main window: menu bar (1), Hierarchy (2), scene tabs with the toolbar and viewport (3), Inspector and Signals (4), and the branch badge (5)"

The pages below follow the order you'd meet things in. If you've never opened
the editor, read the first four and skip the rest until you need them.

- @subpage editor_manual_start. The start window, new projects, the splash
  screen, SDKs, update checks.
- @subpage editor_manual_workspace. Scene tabs, docking and layouts, the drawer,
  the Hierarchy, the Inspector, the Signals panel; then menus and shortcuts.
- @subpage editor_manual_viewport. Transform tools, snapping, view modes, the
  editor camera, the ruler, Show Others.
- @subpage editor_manual_play. The three play modes, what's locked while
  playing, game input.
- @subpage editor_manual_assets. The Asset Browser, tags, importing and
  reimporting artwork, the dialogs at project open.
- @subpage editor_manual_history. The undo graph, the History panel, merges,
  autosave and recovery.
- @subpage editor_manual_logs. The Logs panel and its filters.
- @subpage editor_manual_git. Commits, pulling, pushing, file locking.
- @subpage editor_manual_settings. Project Settings, where each setting is saved,
  editor preferences, and the Extensions page.
- @subpage editor_manual_tools. The Data and Schema editors, extension panels,
  building the game, Help.
- @subpage editor_manual_extensions. Writing editor extensions in C#, tools, asset
  types, viewport tools, custom property editing.
- @subpage editor_extensions_cpp. The editor's C++ SDK, for viewport tools in the
  engine, undo steps, previews, renderers.
- @ref editor_extensions_reference. Every extension type and member, C# and C++, in
  lookup tables.
- @subpage editor_official_extensions. The Curve Editor and the Haptics Editor, the
  panels our own extensions add.

### Where to look

| I want to... | Page |
|---|---|
| open or make a project | @ref editor_manual_start |
| get a lost panel back | @ref editor_manual_workspace (Tools menu) |
| know a shortcut | @ref editor_manual_workspace, @ref editor_manual_viewport |
| change the camera speed | @ref editor_manual_viewport |
| get back something I undid and then overwrote | @ref editor_manual_history |
| recover work after a crash | @ref editor_manual_history |
| bring a mesh or texture in | @ref editor_manual_assets |
| stop a colleague editing the level I'm on | @ref editor_manual_git |
| change a setting for everyone, or just for me | @ref editor_manual_settings |
| add an extension or work on one locally | @ref editor_manual_settings_extensions |
| ship a build | @ref editor_manual_tools |
| add my own panel or asset editor | @ref editor_manual_extensions |
| change how my node's fields are edited | @ref editor_manual_extensions_inspector |
| look up an extension API member | @ref editor_extensions_reference |

The editor runs on Windows and Linux. A few things, like precision-trackpad
gestures, only exist on Windows.

For how the pieces are wired together internally, see @ref arch_editor and
@ref arch_ffi. For a first hands-on walk through, @ref start_editor_tour is
shorter than this section.

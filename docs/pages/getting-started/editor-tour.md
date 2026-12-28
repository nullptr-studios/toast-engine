@page start_editor_tour A tour of the editor

@tableofcontents

This page walks around the editor once, the way you'd show it to someone on
their first day: what each area is for, what it talks to, and the dozen
shortcuts you'll use every minute. Every area has its own page in
@ref editor_manual with the full detail; this one is the map.

## The start window

@image html start_tour_start_window.svg "The start window: the project list (1), search (2), New project (3), Open project (4), Manage SDKs (5), and the SDK label in the footer (6)"

The start window lists projects you've opened before, newest first. From here
you can make a new project, open a `.toast` file from disk, or manage engine
SDKs. Double-clicking a `.toast` file in Explorer skips this window and opens
the project straight away. The editor registers the `.toast` file
association for you in the background when it starts.

Opening a project shows a loading screen with one row per step: git setup on
a new project, the asset database passes, Lua stub sync, and finally "Start
engine" with a "Compile ..." row for each extension that needs building.
@ref start_install has the full list. On a project you open often, it takes
a few seconds.

## The main window

@image html start_tour_main_window.svg "The main window: menu bar (1), Hierarchy (2), scene tabs and viewport toolbar (3), viewport (4), and Inspector and Signals (5). The drawer is hidden here; it slides up from the bottom edge"

@dot
digraph layout {
  node [shape=plaintext, fontname=Helvetica, fontsize=10, fontcolor="#eeeeee"];
  bgcolor="transparent";
  layout [label=<
    <table border="0" cellborder="1" cellspacing="0" cellpadding="8" color="#666666" bgcolor="#2b2b2b">
      <tr><td colspan="3" bgcolor="#3a3a3a">1. Menu bar: Toast Engine, File, Edit, Build, Git, Tools, Window, Help</td></tr>
      <tr>
        <td rowspan="2" width="110" bgcolor="#333333">2. Hierarchy<br/><font point-size="8">the node tree of<br/>the active tab</font></td>
        <td bgcolor="#3a3a3a">3. Scene tabs + viewport toolbar<br/><font point-size="8">tools, snapping, camera, view mode, play</font></td>
        <td rowspan="2" width="110" bgcolor="#333333">5. Inspector | Signals<br/><font point-size="8">fields, scripts and<br/>connections of the<br/>selected node</font></td>
      </tr>
      <tr><td height="120" bgcolor="#1e1e1e">4. Viewport<br/><font point-size="8">what the renderer draws</font></td></tr>
      <tr><td colspan="3" bgcolor="#4a2020">6. The drawer (hold Space): Asset Browser, Logs, extension tools</td></tr>
    </table>
  >];
}
@enddot

That's the default layout. Every panel can be dragged, docked, tabbed or
closed, and **Window > Save Layout As...** keeps an arrangement you like.
**Window > Reset to Default** brings this one back.

### 1. The menu bar

| Menu | What's in it |
|---|---|
| **Toast Engine** | Project settings (Ctrl+,), Extensions (the project's extensions), Close project (Ctrl+Q), Quit Toast Engine (Ctrl+Shift+Q) |
| **File** | New Node file (Ctrl+N), Open Node file (Ctrl+O), Close Node file (Ctrl+W), Save (Ctrl+S), Save as... (Ctrl+Shift+S), Save all nodes (Ctrl+Alt+S) |
| **Edit** | Undo (Ctrl+Z), Redo (Ctrl+Shift+Z or Ctrl+Y), clipboard, Duplicate (Ctrl+D), New child node... (Ctrl+A), Spawn prefab... (Ctrl+Shift+A), Rename (F2), Change type..., Change parent..., Promote to prefab..., and the history graph operations |
| **Build** | Play (F5), Simulate (Shift+F5), Play in player (F6), Recompile extensions (F7), Build project for development (F8) or release (Ctrl+F8), Clean baked lighting cache |
| **Git** | Commit..., Pull (Ctrl+P), Push (Ctrl+Shift+P), Lock Artwork... |
| **Tools** | Show or hide each panel: Hierarchy, Inspector, Signals, History, Locks, Data Editor, Schema Editor, Logs, plus any panels editor extensions add |
| **Window** | Minimize, maximize, and saved layouts |
| **Help** | Documentation (F1) opens this site, plus links to the repository and the bug tracker |

### 2. The Hierarchy

Every open `.tnode` file is a tab in the middle, and the Hierarchy shows the
node tree of whichever tab is active. A *node* is the unit everything in a
scene is made of (@ref start_glossary). The header has **Add** (a new child
node of any registered type), **Load** (an instance of a saved prefab), a
filter box, Expand All and Collapse All.

- Click selects, Ctrl+click adds to the selection, Shift+click selects a range.
- Drag a row onto another to reparent it. Drop on the top or bottom quarter of
  a row to place it before or after instead.
- Drag a node asset from the Asset Browser onto a row to spawn it as a child.
- F2 renames. The names `root`, `world` and `global` are refused because node
  paths use them.
- The eye icon on each row enables or disables the node.

Nodes inside a prefab instance are read-only, because they
belong to the prefab file, not to this scene. Open the prefab to change them.
@ref editor_manual_workspace has every menu entry and rule.

### 3. The viewport toolbar

@image html start_tour_toolbar.svg "The viewport toolbar: tools (1), World/Local (2), snap toggles and steps (3), camera (4), view mode (5), and Play, Simulate, Pause and Play in player (6)"

| Control | Keys | What it does |
|---|---|---|
| Select, Translate, Rotate, Scale, Ruler | Q, E, R, T, Y | The active gizmo tool |
| World / Local | F | Which space the gizmo's axes are in |
| Translate, rotate and scale snapping | G, Shift+G, Alt+G | Toggle each snap. The +/- buttons step through presets (0.01 to 10 for distances, 1° to 90° for angles) |
| Camera mode | | Free (fly) or Orbit. Node3D scenes open in Orbit, others in Free, and the choice is remembered per file |
| Camera speed | wheel while flying | Fly speed: 0.5, 1, 2, 5 (default), 10, 20, 50 |
| View | | Debug views the renderer offers. The list comes from the renderer, so it's empty without one |
| Play, Simulate, Play in player, Pause | F5, Shift+F5, F6 | Run the scene. See below |

W isn't a tool key on purpose: it's the forward key while flying.

### 4. The viewport

The viewport shows what the project's renderer draws for this tab. A new
project has no renderer, so you'll see "This project does not have a
renderer / or it does not implement an editor viewport" until you add one.
Everything else in the editor works without it.

Moving the camera:

| Do this | To |
|---|---|
| Hold the right mouse button | Fly. The cursor hides while you hold it |
| W A S D while flying | Move. Q and E go down and up, Shift goes faster |
| Mouse wheel while flying | Change fly speed |
| Mouse wheel (Orbit mode) | Zoom |
| Ctrl+wheel, or pinch on a trackpad | Zoom |
| Two-finger scroll on a trackpad | Pan |

Click a node to select it. The gizmo of the current tool appears on it; drag
a handle to move, rotate or scale it. @ref editor_manual_viewport covers the
ruler, snapping and extension viewport tools.

### 5. The Inspector and Signals

@image html start_tour_inspector.svg "The Inspector on a PointLight: the header with its name, type and enabled box (1), the filter box (2), the Light class card (3) with its red Area group open (4), and the reset arrow next to Position, which we moved off its default (5)"

The Inspector shows the selected node. From the top: its icon, name (double
click to rename), enabled checkbox and type; a filter box; then one card per
Lua script attached to it (magenta), then one card per C++ class in its
inheritance chain, most derived first. A `DirectionalLight` shows cards for
`DirectionalLight`, `Light`, `Node3D` and `Node`.

Fields come from C++ reflection. Whatever a programmer marked `[[Reflect]]`
shows up here, with the widget its attributes ask for: a slider for
`Slider(0, 1)`, a color picker for `Color`, a unit after the number for
`Unit("m")`. A small arrow next to a field means it's not at its default;
click it to reset. Edits go into the undo history, grouped so that typing a
number is one step, not one per keystroke.

The Signals tab next to it lists the node's signals and what they're
connected to, color-coded by who made the connection: green for the editor,
magenta for Lua, blue for C++. Only editor connections can be deleted here,
because the others are made by code every time it runs. @ref manual_signals
explains signals.

### 6. The drawer

Hold **Space** and a drawer slides up from the bottom; let go and it hides.
**Ctrl+Space** pins it open. It holds the **Asset Browser** and **Logs**, plus
any panels editor extensions add there. You can resize it by dragging its top
edge.

@image html start_tour_drawer.svg "The Asset Browser in the drawer: the folder tree, the breadcrumb bar, the New, Folder and Import buttons, and the search box"

The Asset Browser shows every content folder of the project (`assets://`
and any other databases), plus read-only `core://` folders from the engine
and extensions. Right-click empty space for **New** (Node, Node 3D,
Material, Script, Data, and one submenu per category extensions add). Drag
files from Explorer onto it to import them. Drag an asset onto an Inspector
field to assign it. @ref editor_manual_assets has the rest, including search
syntax (`Type=Script`, `Tag="two words"`).

The Logs panel shows everything the engine, extensions, scripts and the
editor log, with filters by severity and source. A Lua `print()` shows up
here under "Lua". @ref editor_manual_logs covers it.

## Playing

| Command | Keys | What runs |
|---|---|---|
| Play | F5 | The scene, in this tab, through the game's own camera |
| Simulate | Shift+F5 | The scene, in this tab, but you keep the editor camera |
| Play in player | F6 | The scene, as a separate game with its own window |

Pressing F5 or Shift+F5 clones the open scene and runs the clone. Anything you change
while it runs, in the Hierarchy or the Inspector, happens to the clone and is
thrown away when you stop. The file on disk and the tab you were editing are
untouched. That's deliberate: tweak values live to find what feels right,
then write the numbers down and set them after stopping.

Click the viewport to give the running game your keyboard and mouse.
If the game locks the cursor, press the backtick key (the one left of 1) to
get it back. Press F5 again, or the stop button, to stop.

F6 is different. It starts the player, the same program that runs your finished
game, and you can keep editing while it runs. Press F6 again or close the
window when you're done.

@htmlonly
<pre class="mermaid">
stateDiagram-v2
  direction LR
  [*] --> Editing
  Editing --> Playing: F5
  Playing --> Editing: F5 or Stop
  Editing --> Simulating: Shift+F5
  Simulating --> Editing: Shift+F5 or Stop

  Playing --> Paused: Pause
  Paused --> Playing: Pause again
</pre>
@endhtmlonly

While any tab is playing, the other tabs are locked, and **Recompile
extensions** (F7) stops the game before it reloads. @ref editor_manual_play goes through all of it.

## Saving, undo and autosave

Ctrl+S saves the active tab's `.tnode`. A tab that was never saved asks
where to put it. Undo is per tab and isn't a simple stack: it's a graph, so
undoing and then doing something else keeps the old branch around in the
History panel (Tools > History), where you can check it out again.

The editor autosaves open tabs every 60 seconds by default
(`editor.autosave.interval_seconds`, 10 to 3600) into `.toast/cache/autosaves/`.
If it crashes, the next open offers to recover. @ref editor_manual_history
has the details.

## The shortcuts worth learning first

| Keys | Does |
|---|---|
| Space (hold), Ctrl+Space | Show the drawer, pin it |
| Right mouse + WASD/QE | Fly the camera |
| Q E R T Y | Select, translate, rotate, scale, ruler |
| F | World or local axes |
| Ctrl+S | Save the tab |
| Ctrl+Z, Ctrl+Shift+Z | Undo, redo |
| Ctrl+D | Duplicate the selection |
| Ctrl+A | Add a child node |
| F2 | Rename |
| F5, Shift+F5, F6 | Play, simulate, play in the player |
| F7 | Recompile and hot reload every extension |
| Backtick | Get the mouse back from the game |
| Ctrl+, | Project settings |

\hood
The editor is two halves. The window you're looking at is a C# Avalonia app;
the engine and a native C++ editor extension run inside the same process. The
engine ticks on a background thread (the "tick loop"), not on the UI thread,
so a slow frame in the game doesn't freeze the UI, and the UI never touches
engine objects directly. Every panel talks to the engine with protobuf
messages over the event bus: the Hierarchy sends `WorkspaceCreateNode` and
receives `UpdateHierarchyData`, the Inspector receives `InspectorContent`
about twelve times a second for the selected node and sends
`NodeChangeParam` when you edit a field. When C# code has to call the engine
directly, it queues the call onto the tick thread with
`ToastEngine.OnTickThread` and waits. @ref arch_editor draws the whole thing.
\endhood

Next: @ref start_nodes

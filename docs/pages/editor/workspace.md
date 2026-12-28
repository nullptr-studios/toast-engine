@page editor_manual_workspace The workspace: docking, hierarchy and inspector

@tableofcontents

Every node file (`.tnode`) you open becomes a tab in the middle of the main
window. We call an open tab a **workspace**: the engine holds a live copy of that
node tree, separate from every other tab, and the panels around it show whichever
tab is in front. Switch tabs and every panel swaps to the new tree.

@image html editor_workspace_layout.svg "Two scene tabs open: Hierarchy (1), the tab strip (2), toolbar and viewport (3), and the Inspector and Signals tabs (4)"

## The default layout

The Hierarchy sits on the left, the Inspector and Signals share a tabbed dock on
the right, and each side takes 16% of the width. The scene tabs fill the middle.
Four more panels exist but start hidden: History, Locks, the Data Editor and the
Schema Editor.
Open any of them from the **Tools** menu, which lists every panel as a checkbox
(extension panels too, added each time the menu opens).

Panels dock the way you'd expect from Visual Studio or Rider: drag a tab by its
title onto the dock guides to move it, or out of the window to float it. Closing
a panel only hides it, and reopening it puts it back where it was. A panel you
dock against the left or right edge snaps to 16% wide; one docked top or bottom
takes half.

### Saved layouts

The **Window** menu holds layouts. "Default" is always there. "Save Layout As..."
stores the current arrangement under a name, which then appears as a radio item
you can switch to. "Save Layout" and "Delete Layout..." act on the active one and
are grayed out on Default. "Reset to Default" throws away your arrangement. You
can't switch layouts while a game is playing.

@image html editor_workspace_window_menu.svg "The Window menu on the Default layout, where Save Layout and Delete Layout... are grayed out"

Layouts are per project, in `.toast/cache/layouts/`. The arrangement you close
the editor with is restored next time, along with the tabs you had open.

## The drawer

The Asset Browser and Logs don't take space in the dock. They live in a drawer
that slides up from the bottom of the window, which the code calls the toast zone.

@image html editor_workspace_drawer.svg "The drawer pinned open over the viewport with the Asset Browser tab active. Drag its top edge (1) to resize it"

- Hold **Space** to show it; let go and it slides away.
- **Ctrl+Space** pins it open. Press it again to unpin.
- Drag its top edge to resize it (at least 100 px, and at least 100 px of window
  left above it).

Space does nothing while a text box has focus, and nothing while a game owns the
keyboard. While the drawer is open the gizmo hotkeys are off, so typing in the
asset search doesn't switch your tool.

Extension panels with drawer placement land here as extra tabs. See
@ref editor_manual_extensions.

## The Hierarchy

The Hierarchy shows the node tree of the front tab. Each row has a type icon in
the type's color and a checkbox on the right that enables or disables the node.
Connector lines keep deep trees readable.

@image html editor_workspace_hierarchy.svg "The Hierarchy header: Add and Load (1), show prefab contents (2), Expand all and Collapse all (3), the filter (4), and a row's enabled checkbox (5)"

The header has **Add** (a new child node, picked from the node type list),
**Load** (spawn a node file as a child, which is how you place a prefab), a toggle
to show what's inside prefab instances (read-only), **Expand all**, **Collapse
all** and the "Filter nodes..." box. Collapse all keeps the selected node and its
parents open.

### Selecting and moving

Click selects. Ctrl+click adds or removes a row, Shift+click selects the visible
range from the last click. Clicking the row that's already the only selection
folds or unfolds it. Right-click on empty space clears the selection, and the menu
you get there acts on the root.

Drag a row to move it. Drop on the top or bottom quarter of a row to put it
before or after (a red line shows where), or on the middle to make it a child.
The root can't be dragged, and nothing can be dropped into a prefab instance.
Dragging a node asset from the Asset Browser onto a row spawns it as a child.

\note A reparent keeps the node's local transform, not its world position, so a
node can jump when you drop it under a parent that's moved or rotated.

### The row menu

Right-click a row for the full set. Most have the same shortcut in the Edit menu:

| Item | Shortcut | Notes |
|---|---|---|
| Add Node | Ctrl+A | Opens the node type picker |
| Load Node File | Ctrl+Shift+A | Spawns a prefab as a child |
| Cut / Copy / Paste | Ctrl+X / C / V | Paste goes next to the selected node; cut removes the original only after you paste |
| Paste as Child | Ctrl+Shift+V | |
| Change type | | Keeps the uid, name and children; fields start from the new type's defaults |
| Rename | F2 or double-click | Enter commits, Escape cancels |
| Duplicate | Ctrl+D | |
| Move up / Move down | Ctrl+Up / Ctrl+Down | Among siblings |
| Change parent | | Picks the new parent from a tree dialog |
| Promote to Node file | | Saves the subtree as a prefab and replaces it with an instance |
| Save / Save as... | Ctrl+S / Ctrl+Shift+S | On the root row only |
| Delete | Delete | |

### The pickers

Add Node, Change type, Load Node File, Change parent and every asset or node slot open the same kind of dialog: a
search box over a list or tree, with **Select** and **Cancel**. The node type picker groups types by the extension
that provides them, and only offers types from extensions that are loaded; the asset picker shows each asset's type and path, and hovering a row with a thumbnail shows it
in a popup.

@image html editor_workspace_picker.svg "The Add Node picker with cu typed into the search box (1): the tree keeps only Cube and its parents, and the row (2) shows which extension provides it. Create and Cancel sit at the bottom (3)"

| Key | In the search box | In the list |
|---|---|---|
| typing | Filters as you type (fuzzy) | |
| Enter | Moves to the results and selects the first | Accepts the selected row |
| Escape | Clears the search; if it's already empty, moves to the results | Cancels |
| Right / Left | | Expands / collapses a folder or group |
| Double-click | | Accepts a row, or opens and closes a folder |

Rows that can't be picked (a folder in an asset picker, a node of the wrong type) can't stay selected, so Select
never sees them.

The paste buffer is shared by every tab, so you can copy a node in one scene and
paste it into another. "root", "world" and "global" are reserved names and the
rename is refused with a "Reserved Name" warning.

Extensions can add a **Bake** item here for their own node types (mafia-voxels does,
for voxel volumes).

## The Inspector

Select a node and the Inspector shows everything about it, top to bottom:

1. A header with the type icon, the name (double-click to rename), the type and
   an enabled checkbox.
2. "Filter parameters..." which narrows every card to matching fields.
3. Warnings and errors the node reports about itself, in orange or red.
4. One magenta card per Lua script on the node, with its script variables.
5. One card per class in the node's inheritance chain, most derived first: a
   `DirectionalLight` shows DirectionalLight, Light, Node3D, then Node.

@image html editor_workspace_inspector.svg "Inspector with the Pong Ball selected: the header with its type and enable box (1), Filter parameters (2), the Ball class card (3), node slots for the paddles (4) and a vec3 with colored axis labels (5)"

Inside a class card, fields come in colored groups, which start folded. Methods the C++ class tags as buttons appear at the bottom of the card.
Fold state is remembered per node.

The widget for each field comes from its C++ type and reflection attributes: a
`vec3` gets three drag boxes with red, green and blue axis labels, a `Handle<T>`
gets an asset slot you can drop onto, a field with `Slider(0, 1)` gets a slider,
and so on. @ref manual_reflection lists the attributes. Script variables get the
same widgets from their Lua annotations (@ref scripting_vars).

A few behaviors worth knowing:

- Changed values show a small reset arrow that puts the C++ default back.
- Drag a number box to scrub it; click without moving to type. The integer part
  drags in coarse steps, the fractional part in fine ones.
- Edits go to the engine as you make them. A burst of typing or one long drag
  becomes a single undo step once you stop for about half a second.
- Right-click a field, array element, group or whole card for **Copy** and
  **Paste**. Paste only lights up when what's on the clipboard fits.
- With several nodes selected you only see the classes they all share, and script
  cards are hidden. An edit applies to every selected node, except transforms.
- Nodes inside a prefab instance are read-only. Open the prefab to change them.

\hood
The engine streams the focused node as `InspectorContent` and
`InspectorLuaContent` about 12 times a second; edits go back as
`NodeChangeParam` / `NodeChangeLuaParam`, all values as text. A field you
touched in the last 250 ms isn't overwritten by the stream, which is what keeps a
drag from fighting the echo. Quaternions are shown and edited as Euler degrees.
See @ref arch_editor for the event list.
\endhood

### Every field widget

The Inspector picks one of fifteen widgets for each field. The kind comes from the field's C++ type (or the script
variable's Lua value), and a few reflection attributes switch it to something more specific.

| Widget | You get it for | How it behaves |
|---|---|---|
| Number | `f32`, `f64` | Integer part and fraction are separate drag zones: dragging the integer moves by the coarse step, the fraction by the fine step, one step per 4 px. The wheel does the same. A press that moves less than 3 px opens a text box; Enter or clicking away commits, Escape cancels, text that doesn't parse is dropped |
| Integer | integer types | Same as Number, whole values only |
| Slider | `[[Reflect, Slider(min, max)]]` on a number | A filled bar. Clicking jumps to that point, dragging follows the pointer, double-click types a value. Always clamped |
| Checkbox | `bool` | The whole field is the hit target, and it reads `true` or `false` next to the box |
| Text | `std::string` | Shows the text; click to edit. The value only changes when you commit, so one edit is one undo step |
| Dropdown | `[[Reflect, Enum(...)]]`, a string with `Options`, a Lua `---@enum` | More than 12 options gets a search box (fuzzy) with arrow-key navigation; only the first 150 matches render. Grouped options fold, except the first group and the one holding the value |
| Vector 2/3/4 | `glm::vec2/3/4` | One drag box per component with an X (red), Y (green), Z (blue) or W (magenta) label. When the panel gets narrow it drops the unit, then the labels shrink to thin color bars, then decimals go, and finally the components stack vertically |
| Rotation | `glm::quat` | A Vector 3 of Euler degrees. The engine converts both ways |
| Color 3/4 | `vec3`/`vec4` with `[[Reflect, Color]]`, Lua `color3`/`color4` | A swatch plus a drag box per channel (coarse step 0.1, fine 0.01). Channels aren't capped at 1, so HDR values work; alpha is clamped to 0 to 1. Clicking the swatch opens a picker with an "HDR intensity" slider from 1x to 10x |
| Asset slot | `assets::Handle<T>`, Lua asset slots | Shows the asset's name and type icon. Click the box icon (or an empty field) to pick from a list filtered to the type; drop a card from the Asset Browser; click the name to reveal it in the browser. A missing asset gets a red border and "(name missing)" |
| Node slot | `toast::Box<T>`, Lua node slots | Shows the node's name and icon. Click to pick from the tree (filtered to the type and its subtypes), or drop a Hierarchy row on it. A node that's gone shows "(Name missing)" |
| Array | `std::vector<T>`, Lua arrays | One row per element with a grip to drag-reorder (a red line shows where it goes), an X to remove, and an Add button |
| Layers | an int with `[[Reflect, Layers("other_field")]]` / `LayersExcluded` | A grid of 32 physics-layer cells, each cycling disabled, included, excluded (@ref editor_manual_settings) |
| Read-only text | types the Inspector can't edit, and any field marked `ReadOnly` | Plain text |
| Button | a method with `[[Reflect, Button("Label")]]` | Runs the method, as one undo step |

On asset and node slots, with the mouse over the field, **Delete** or **Backspace** clears it. Their right-click menu
has **Select...**, **Show in asset browser** (or **See in hierarchy**), **Clear**, and Copy/Paste.

@image html editor_workspace_widgets.svg "One of each widget on a test node: a number with a unit (1), a slider (2), a checkbox (3), text (4), a dropdown (5, this one has 14 options so it opens with a search box), a vector with colored labels (6), a color (7), an asset slot (8), a node slot (9), an array with drag grips (10) and a method button (11)"

@image html editor_workspace_vector_compact.svg "One vec3 field with a meter unit at four widths. With room it shows labels, all decimals and the unit; then it drops the unit, then swaps the labels for thin color bars, then drops decimals one at a time, and when even that won't fit it stacks the components at full detail"

### Copy and paste in the Inspector

Every right-click menu in the Inspector has Copy and Paste for what you clicked:

| Right-click on | Menu | Copies |
|---|---|---|
| A field | Copy / Paste | That field's value |
| One component of a vector or color | Copy X (or Y, Z...) / Copy Vector / Paste | One number, or the whole vector |
| An array element | Copy Element / Paste Element | One element |
| A subgroup header | Copy Subgroup / Paste Subgroup | Every field in it |
| A group header | Copy Group / Paste Group | Every field in it |
| A class card header | Copy Class / Paste Class | Every field of that class level, e.g. all of Node3D |

The clipboard is the system clipboard, under its own format, so you can copy between two editor windows. Paste is
grayed out unless the value fits, and the rules are lenient where it's safe:

- Numbers paste into numbers: a float into an int field works if it's whole and in range, and every paste is
  clamped to the target's range.
- `vec3` and `color3` paste into each other, as do `vec4` and `color4`. A single number pastes into one component.
- Dropdowns paste by label, and only between dropdowns with the same option list.
- Node references need a node of the target's type or a subtype, asset references the same asset type (or a
  compatible one: a material instance into a material slot).
- Group, subgroup and class pastes only go to a section of the same kind (same class name, same group), and match
  fields by name.

Each paste is one undo step, however many fields it touched.

### Several nodes at once

Select several nodes in the Hierarchy and the Inspector shows only the class cards they all share. A `MeshNode` and a
`Light` selected together show Node3D and Node, nothing else. Script cards are hidden. Change a field and the edit
goes to every selected node, each as its own undo step. Two things stay per node: the transform (position, rotation,
scale and their world versions) and the Scripts list. Those only change on the focused node, because "put all of
these at the same position" is never what anyone means. Move a
multi-selection with the gizmo instead, which moves them all by the same amount.

### Prefab instances

A node placed from a prefab (with **Load** or by dragging a node file in) is an instance. Its root row in the
Hierarchy can be edited like any node: the level saves only the fields you changed, as overrides on top of the prefab.
Everything inside the instance is read-only in the Inspector, and nothing can be dropped into it. To change those,
open the prefab itself (double-click it in the Asset Browser). Every instance picks up the change the next time it's
built.

When you edit a prefab that's placed in a level, the level's own overrides still win for the fields it overrides.
Be careful with the reset arrow on an instance root: it puts back the C++ default, not the prefab's value, so it
writes an override of its own when the prefab had changed that field.

Script variables work the same way, with one more layer: the script's default, then the prefab's `~lua` override, then
the instance's (@ref scripting_vars).

@image html editor_workspace_prefab_instance.svg "A crate prefab placed in the yard with the prefab-children toggle (1) on. The instance root (2) is a normal node you can edit. Its insides (3) are grayed out in the Hierarchy, and with Lid selected the Inspector (4) shows its values but won't let you change them"

## The Signals panel

The Signals tab next to the Inspector lists the signals the selected node
declares and what each is connected to. Connection lines are colored by where
they were made: blue in C++, magenta in Lua, green in the editor. Only the green
ones are yours to delete here; the others live in code.

@image html editor_workspace_signals_panel.svg "The Signals tab for a node with a script: an editor connection (1, green), a C++ connection (2, blue) and a Lua connection (3, magenta). The four lifecycle signals at the bottom come from Node"

Right-click a signal for "Add connection" or "Remove all connections". Right-click a green connection for
"Delete". "Add
connection" opens a dialog where you pick a target node and one of its functions,
then drag the signal's parameters onto the function's parameters. A function
parameter can also take a literal value instead. How signals work is in
@ref manual_signals and @ref scripting_events.

@image html editor_workspace_signal_dialog.svg "The target node (1) and its function (2). The signal's arguments sit above as chips (3); each function parameter (4) takes a chip or a typed value"

## Saving and closing tabs

**Ctrl+S** saves the front tab, **Ctrl+Shift+S** saves it under a new name (and
reopens the tab from the new file), **Ctrl+Alt+S** saves every tab. A tab that was
never saved asks for a path. Saving is disabled while any tab is playing.

A modified tab shows a small dot before its name. Closing it (Ctrl+W or the tab's X) asks
Save / Don't Save / Cancel. Closing the project or the whole editor with unsaved tabs
asks once, with every file in one list:

@image html editor_workspace_unsaved.svg "Ctrl+Q with one modified scene. Each unsaved file is listed with its type (1). Discard All and Save All (2) answer for the whole list, and Cancel keeps the project open"

Unsaved work is also written to an autosave every minute; see
@ref editor_manual_history.

If the file is a git-lfs lockable file that someone else has locked, opening and
saving it go through the lock checks described in @ref editor_manual_git.

## Menus and shortcuts

The menu bar has eight menus. Here's every item in them, with its shortcut. Items marked "planned" are shown but
grayed out; they aren't built yet.

@image html editor_workspace_menus.svg "The Edit menu: undo and redo, then the clipboard, node and revision sections"

**Toast Engine**

| Item | Keys | Does |
|---|---|---|
| Project settings | Ctrl+, | Opens Project Settings (@ref editor_manual_settings) |
| Extensions | | Opens Project Settings on the Extensions page (@ref editor_manual_settings_extensions) |
| Toast Engine settings | | Planned |
| Search for updates... | | Planned. The start window checks on its own (@ref editor_manual_start) |
| Close project | Ctrl+Q | Asks about unsaved work, then goes back to the start window |
| Quit Toast Engine | Ctrl+Shift+Q | Asks about unsaved work, then exits |

**File**

| Item | Keys | Does |
|---|---|---|
| New Node file | Ctrl+N | A new, unsaved scene tab |
| Open Node file | Ctrl+O | Picks a `.tnode` and opens it in a tab |
| Close Node file | Ctrl+W | Closes the front tab, asking about unsaved changes |
| Save | Ctrl+S | Saves the front tab |
| Save as... | Ctrl+Shift+S | Saves under a new name and reopens the tab from it |
| Save all nodes | Ctrl+Alt+S | Saves every open tab |

**Edit**

| Item | Keys | Does |
|---|---|---|
| Undo / Redo | Ctrl+Z / Ctrl+Shift+Z (or Ctrl+Y) | @ref editor_manual_history |
| Cut / Copy / Paste | Ctrl+X / Ctrl+C / Ctrl+V | On the selected nodes |
| Paste as Child | Ctrl+Shift+V | |
| Duplicate | Ctrl+D | |
| Delete | Delete | |
| New child node... | Ctrl+A | The node type picker |
| Spawn prefab... | Ctrl+Shift+A | Picks a node file and places it as a child |
| Rename | F2 | |
| Toggle enabled | | Same as the circle at the end of the row |
| Change type... | | |
| Change parent... | | |
| Move up / Move down | Ctrl+Up / Ctrl+Down | Among siblings |
| Promote to prefab... | | Saves the subtree as a node file and replaces it with an instance |
| Checkout revision | | Jumps the scene to the revision selected in History |
| Cherry-pick revision | | Applies just that revision's change on top of the current state |
| Merge revision | | Merges that branch of the history into the current one |

**Build**

| Item | Keys | Does |
|---|---|---|
| Play | F5 | @ref editor_manual_play |
| Simulate | Shift+F5 | |
| Play in player | F6 | |
| Recompile extensions | F7 | Rebuilds and hot-reloads every extension (@ref editor_manual_tools) |
| Build project (development, RelWithDebInfo) | F8 | A packaged build with debug info |
| Build project (release) | Ctrl+F8 | A packaged release build |
| Clean baked lighting cache | | @ref editor_manual_tools |

**Git** (only with a git repository; @ref editor_manual_git)

| Item | Keys | Does |
|---|---|---|
| Commit... | | The commit window |
| Pull | Ctrl+P | |
| Push | Ctrl+Shift+P | |
| Lock Artwork... | | Locks source art files through git-lfs |

**Tools** lists every panel as a checkbox: Hierarchy, Inspector, Signals, History, Locks, Data Editor, Schema Editor,
then a separator, then Logs and every extension panel. Tick one to show it, untick to hide it. The extension part is rebuilt
each time the menu opens.

**Window** has Minimize, Maximize and Restore, then the layout items described under "Saved layouts" above.

**Help**

| Item | Keys | Opens |
|---|---|---|
| Documentation | F1 | This site, https://docs.nullptr.es |
| Github repository | | https://github.com/nullptr-studios/toast-engine |
| Github project | | The team's project board |
| Report Bug | | The bug tracker board |
| About | | A small credits window; click the picture to change it, click anywhere else to close it |

### Every shortcut

Here's every keyboard shortcut outside the viewport. Viewport keys are on
@ref editor_manual_viewport.

| Keys | Does |
|---|---|
| Ctrl+, | Project Settings |
| Ctrl+Q | Close project, back to the start window |
| Ctrl+Shift+Q | Quit |
| Ctrl+N / Ctrl+O / Ctrl+W | New node file / open / close tab |
| Ctrl+S / Ctrl+Shift+S / Ctrl+Alt+S | Save / save as / save all |
| Ctrl+Z | Undo |
| Ctrl+Shift+Z or Ctrl+Y | Redo |
| F5 / Shift+F5 / F6 | Play / simulate / play in the player |
| F7 | Recompile extensions |
| F8 / Ctrl+F8 | Build the game (development / release) |
| Ctrl+P / Ctrl+Shift+P | Git pull / push |
| F1 | Open these docs |
| Space, Ctrl+Space | Peek at / pin the drawer |

The edit shortcuts (undo, copy, delete...) act on the scene only when
focus is in the viewport, Hierarchy, Inspector or History. In a text box Ctrl+C
copies text, and inside an asset editor the scene is left alone.

\note Older builds showed Alt+number shortcuts next to the Tools menu items. They
never did anything and were removed; the menu has no shortcuts now.

Next: @ref editor_manual_viewport.

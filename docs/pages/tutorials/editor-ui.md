@page tutorial_editor_ui 8. Good UI for editor tools

@tableofcontents

The census tool from @ref tutorial_editor_tool works, but it doesn't look like
the editor. Its button is taller than every other button on screen, its text is
a different size from the inspector's, its list has no idea which numbers
matter, and when there's nothing to show it shows nothing. None of that is a
bug. It's what stock Avalonia controls look like before anyone styles them,
and every extension starts there.

This tutorial rebuilds that view as `CensusPanel.axaml`, one change at a time,
using the controls and resources the editor's own panels use. Along the way it
adds an action that can be undone with Ctrl+Z, because a tool that changes the
scene without going through the History panel is the fastest way to lose a
user's trust. The rules come from the editor itself (the inspector, the import
window, the generic data editor) and from the extensions that already follow
them: the curve editor in toast-curves and the voxel editor in mafia-voxels.

@image html editor_ui_before.svg "Before: the basic view from tutorial 7. The Fluent button (1) is taller than anything else in the editor, the summary (2) is the same size and color as the data, and the list (3) gives every row the same weight"

@image html editor_ui_after.svg "After: CensusPanel in the side dock beside the viewport. The summary (1) is muted, the options (2) sit in a card, every type has a share bar behind its name (3) and a row button (4), and the Trees card (5) is docked at the bottom"

@ref tutorial_editor_ui_kit is the reference that goes with this page: every
control and class the editor offers, plus its resources and colors with their values.

## How the editor looks, in five rules

Before the steps, the rules the steps apply. If a panel follows these five,
it fits in.

| Rule | In practice |
|---|---|
| **Dense.** | Rows are 26 px (`CompactControlHeight`), text is 13 px (`CompactFontSize`), gaps are 4 px (`CompactGap`). An editor panel competes for space with four others. |
| **Depth by shade.** | Darker is further back. Panels sit on `Bg2`, cards on `Bg3`, and input fields are *darker* holes in them (`Bg1`). |
| **Color means something.** | Accents mark state and category, never decoration. Red is the editor's accent and errors, Green is good or "on", Orange is a warning, Blue is information. |
| **Fields look like the inspector's.** | A boolean is a `BoolBox`, a string a `StringBox`, a number a drag box, all in a `LabelValueRow`. Users already know how those behave. |
| **Every change can be undone.** | Edits to the scene go through the workspace history. Edits to a file mark the tool dirty, save with Ctrl+S, and autosave. |

@dot
digraph depth {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fontcolor="#fafafa", color="#555555"];
  edge [color="#888888"];
  bg1 [label="Bg1 #121111\ninput fields, wells", fillcolor="#121111"];
  bg2 [label="Bg2 #1f1d1e\npanel background", fillcolor="#1f1d1e"];
  bg3 [label="Bg3 #2b2a2a\ncards, groups", fillcolor="#2b2a2a"];
  bg4 [label="Bg4 #383637\nhover, bars, selection", fillcolor="#383637"];
  bg5 [label="Bg5 #454343\nborders, pressed", fillcolor="#454343"];
  bg1 -> bg2 -> bg3 -> bg4 -> bg5 [label="nearer", fontcolor="#aaaaaa", fontsize=9];
}
@enddot

## Step 1: the panel itself

Start the `UserControl` with the panel background and the standard padding,
both from resources rather than literal values:

```xml
<UserControl ...
             xmlns:elements="using:editor.Components.Elements"
             xmlns:lucide="using:Lucide.Avalonia"
             Background="{StaticResource Bg2}"
             Padding="{StaticResource CompactPanelPadding}">
```

The dock doesn't paint a background behind your content, so a view without
one shows whatever the dock's theme uses, which is close to `Bg2` but not
the same, and the seam shows. `CompactPanelPadding` is 6 px on every side.

The two namespaces give you the editor's field controls (`elements:`) and
Lucide icons (`lucide:`). Both assemblies come in through
`EditorExtension.props`; you don't add package references.

\note Use `StaticResource` for the editor's resources. They're defined once
in the editor's `App.axaml` and never change at runtime: the editor ships one
dark theme. `DynamicResource` also works but costs a little more. Save it
for resources your own code replaces.

## Step 2: a header row with an icon button

The basic view lined up a text button, a checkbox and a text box in one row,
each at its own default height. The editor puts a tool's primary action in its
header as an icon button, with a muted status line beside it:

@snippet editor_tool/editor/CensusPanel.axaml header

`compact-control` brings the button down to 26 px and `compact-icon` makes it
square with the icon centered. The icon is 14 px with a 2.5 stroke, which is
what the editor's own toolbars use at this height; `CompactIconSize` (16) is
for icons standing alone in a row. The tooltip says what the button does in
words, because an icon on its own rarely does.

`DockPanel` is the workhorse layout here. Children docked to an edge take what
they need, and the last child fills the rest. That's why the status
`TextBlock` comes last and gets `TextTrimming`: when the panel is narrow, the
text gives way and the button stays.

## Step 3: cards for groups of fields

Group related controls in a card: one shade lighter than the panel, rounded,
with a little padding. The editor's import window and data editor use exactly
these values, so we define them once as a local style:

@snippet editor_tool/editor/CensusPanel.axaml styles

Local styles in `UserControl.Styles` only apply inside this control, so they
can't leak into the rest of the editor, and other extensions' styles can't leak
into yours. Keep class names short and descriptive (`card`, `head`, `muted`);
the editor's own panels use the same names for the same ideas.

## Step 4: fields that behave like the inspector's

The options move into a card, and the stock `CheckBox` and `TextBox` become
the editor's field controls inside `LabelValueRow`s:

@snippet editor_tool/editor/CensusPanel.axaml options

That looks like a cosmetic swap. It isn't. What you get for free:

| Stock control | Editor control | What changes for the user |
|---|---|---|
| `CheckBox` with its own label | `LabelValueRow` + `BoolBox` | Label on the left, value on the right, exactly like every inspector field. The label column can be dragged wider, and the width is remembered per field. |
| `TextBox` | `StringBox` | Commits on Enter or focus loss instead of every keystroke, matches the inspector's font and padding, and `Wrap="False"` keeps it one line. |
| `NumericUpDown` | `DragFloatBox`, `DragIntBox`, `SliderBox` | Drag the label to scrub the value. Steps, units and limits come built in. |
| `ComboBox` | `EnumBox` | Searchable, grouped options. |

The `compact-field` class sizes every editor field to the compact row height.
Labels are Title Case ("Include Disabled"), the same way the inspector
prettifies a reflected field name like `include_disabled`. If your tool edits
values that also appear in the inspector, use the same label, so people can
recognize the setting in both places.

@image html editor_ui_fields.svg "The Options card up close. Include Disabled is a BoolBox (1) and Filter a StringBox (2), with their labels (3) in the same column width and height the inspector uses"

## Step 5: lists that say what matters

A list of numbers is hard to read when every row looks the same. Two cheap
changes fix most of it: a bar behind each row showing its share of the
largest count, and numbers in a monospaced font, right-aligned, so their
digits line up:

@snippet editor_tool/editor/CensusPanel.axaml rows

The bar is a `ProgressBar` with a transparent background and `Bg4` fill,
sitting behind the text in the same grid cell. It reads at a glance and
stays quiet, which an accent color wouldn't.

The other half of that snippet is the **empty state**. When there's no scene
tab open, the census has nothing to count, and the basic view showed an empty
rectangle. The panel says what to do instead, in muted text in the middle. Every list in
your tool deserves one of these: "Nothing selected", "Open a scene tab",
"No sounds are playing". An empty rectangle looks broken.

The Trees card at the bottom follows the same pattern for a short list where
each row has a name and a state:

@snippet editor_tool/editor/CensusPanel.axaml owners

\hood
For tools that are mostly numbers (profilers, stats, live counters), the
editor has a whole kit in the `editor.Tools` namespace: `ToolView` as the
root, `TextBlock` classes `muted`, `good`, `warn`, `bad`, `info`, `accent`,
`head` and `big`, share bars (`Grid.share`), tables with sortable headers,
line plots and histograms, and a `ToolViewModel` that refreshes every 100 ms
and shows "Waiting for the engine" until data arrives. The built-in
performance tools are made of it, and so is `PhysicsPerfView.axaml` in
mafia-physics. @ref tutorial_editor_ui_kit lists all of it.
\endhood

## Step 6: actions that can be undone

Each row in the panel gets a button that disables every node of that type in
the active tab. That's a change to the scene, so it has to behave exactly
like an edit made in the inspector: undoable, listed in the History panel,
and marking the tab as modified.

You don't build undo yourself. The scene lives in the engine, and the editor's
C++ SDK gives you `IWorkspace::record`: run your change inside it and the
editor snapshots the tree before and after, and turns the difference into one
History step. The C# side just asks for the change:

@snippet editor_tool/editor/CensusViewModel.cs undo

The C++ side does the work inside `record`:

@snippet editor_tool/src/census/census_extension.cpp undo

The button in the row binds to the view model's command, reaching past the
row's own data context:

```xml
<Button Command="{Binding $parent[UserControl].((local:CensusViewModel)DataContext).DisableCommand}"
        CommandParameter="{Binding}" ... />
```

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant P as CensusPanel (C#)
  participant E as Census extension (C++)
  participant W as IWorkspace
  participant H as History panel
  P->>E: SetTypeEnabled{type, false}
  P->>E: RequestNodeCensus
  E->>W: record(entry, mutation)
  W->>W: snapshot, run mutation, snapshot
  W->>H: one step: "Disable every toast::Node3D (12)"
  E->>P: NodeCensusReport (disabled nodes gone)
  Note over H: Ctrl+Z restores all twelve
</pre>@endhtmlonly

A few details make this behave:

- **One step per user action.** The whole batch is one `record` call, so
  Ctrl+Z restores every node at once. Twelve separate steps would be twelve
  presses.
- **A subject a person can read.** The History panel shows `subject`, plus
  `previous_value` and `current_value` when they're set. "Disable every
  toast::Node3D (12)" beats "change".
- **The right operation.** `HistoryOperation::enable` for this; `change_value`
  is the default and fits most field edits. The panel uses it for the icon.
- **Collect first, then change.** Enabling a node walks its children and fires
  callbacks, so we gather the targets before mutating anything.
- **Play mode.** In a play workspace history is off and `record` just runs the
  mutation. That's what you want: nothing a game does at runtime should land
  in the scene's undo stack.

@image html editor_ui_history.svg "The History panel after pressing the row button on physics::Trigger. The new step (1) is one entry for all eight nodes, and its tooltip (2) shows the whole subject. The census went from 46 nodes to 14 with that one click, because each coin is a trigger and its children went with it"

\hood
The inspector doesn't call `record` for each keystroke. It opens a history
*transaction* (`WorkspaceHistoryTransaction`, a proto event) when you start
editing a field, sends every intermediate value straight away so the viewport
updates live, and commits the transaction after 450 ms without input or when
you move to another field. Dragging a number across fifty values is one undo
step. If your tool has a slider that edits the scene continuously, do the
same: open a transaction on the first change and commit it when the drag ends.
\endhood

### Tools that edit files instead of the scene

An asset editor (curves, graphs, dialogue trees) owns its file, so the scene's
history doesn't apply. The conventions there come from `ToastTool` and from
toast-curves:

| Convention | How |
|---|---|
| A `*` after the file name while there are unsaved changes | Keep an `IsDirty` property in the view model and put `"name *"` in your title when it's set. Override `ToastTool.IsDirty` to return it. |
| Ctrl+S saves | A `KeyBinding` with `Gesture="Ctrl+S"` in `UserControl.KeyBindings`, bound to a `SaveCommand`. Override `ToastTool.Save` to call the same thing, so "save all" and the quit prompt include your file. |
| Closing asks first | Override `ConfirmClose` and show a `MessageModal` with `ModalButtons.OkNoCancel` and `OkLabel: "Save"`, titled "Unsaved Changes", like the curve editor does. |
| Autosave and recovery | Implement `IAutosavable` and return it from `ToastTool.Autosavable`. The editor writes to `cache://autosaves/` every 60 s by default and offers recovery when an autosave is newer than the file. |
| An undo stack inside the file | Yours to build; the workspace history only covers scenes. Keep it per open document and clear it on load. |

## Step 7: inspector conventions

Your tool's fields should feel like the inspector's, and the cleanest way to
get that for node data is not to build fields at all: describe the data in
C++ and let the inspector draw it. Reflection attributes on the field decide
how it looks:

| You want | Attribute on the C++ field |
|---|---|
| A unit after the number | `Unit("m/s")` |
| Limits | `Range(0, 1)` |
| A different label | `Name("Speed")` |
| Fields grouped under a colored header | `Group("Physics")` |
| Shown but not editable, or not shown | `ReadOnly`, `Hidden` |
| A button that runs a method | `Button` on the method |
| An editor-side action | `EditorAction("id")`, handled by `host.AddEditorAction` |

@ref manual_reflection lists every attribute. The physics example in
@ref tutorial_physics uses `Unit` and `Range` on its `RigidBox` node.

When a node type deserves its own layout (a few sections in a specific
order, some fields hidden), an extension can give an inspector a profile. The
voxel editor in mafia-voxels does this for its own tab:

```cs
Inspector = new InspectorViewModel(Hierarchy) {
    Id = "VoxelInspector", Title = "Inspector",
    Profile = new InspectorProfile(SectionsFor, FirstScriptOnly: true)
};

static IReadOnlyList<InspectorSection>? SectionsFor(string type) => type switch {
    "VoxelLine" => [
        new InspectorSection("Line", "Green", "BoxMesh", ["position", "size", "axis", "mode"]),
        new InspectorSection("Model", "Green", "MeshItem", ["m_model", "m_palette"])
    ],
    _ => null    // everything else gets the normal class cards
};
```

Each `InspectorSection` is a card with a title, a color key from the editor
palette, an icon from the editor's node icon set. Then come the fields it holds, by
field name or as `"group:<name>"` for a whole reflected group. Returning
`null` keeps the default layout for that type. A profile applies to an
inspector you create; the docked Inspector stays as it is.

\note There's no API for replacing the editor control of a single field type
across the whole inspector. If you need one, use a profile, an editor action,
or a schema widget (`x-toast-widget`) for data assets, all covered in
@ref editor_manual_extensions.

## Step 8: color and theme

The editor ships one theme, dark, and its colors are plain resources you
reference by key. The full palette is in @ref tutorial_editor_ui_kit; the
ones you'll reach for:

| Key | Use it for |
|---|---|
| `Bg1` to `Bg5` | Depth, as in the diagram above. |
| `Text`, `TextMuted` | Primary and secondary text. Status lines, units and empty states are muted. |
| `Red` | The editor's accent: the primary action in a header, selection, errors. Use it sparingly or it stops meaning anything. |
| `Green`, `Orange`, `Blue` | Good, warning, information. |
| `DarkX`, `BrightX` | Backgrounds and highlights in the same hue, e.g. `DarkRed` behind an error row. |

When a view model picks a color (a category, a severity), store the key as a
string and let the view convert it with `ResourceBrushConverter`, so the view
model doesn't depend on Avalonia. In code-behind,
`EditorColorPalette.Resolve("Bg1")` gives you the `Color`.

## Before and after

| | Basic view | Census panel |
|---|---|---|
| Height of a control | 32 px (Fluent default) | 26 px |
| Text size | 14 px | 13 px, headings 14 |
| Primary action | Text button in a row of controls | Icon button in the header, with a tooltip |
| Options | `CheckBox`, `TextBox` | `BoolBox`, `StringBox` in `LabelValueRow`s, in a card |
| Counts | Plain text | Monospaced, right-aligned, with a share bar |
| Nothing to show | An empty rectangle | "Open a scene tab to count its nodes" |
| Changing the scene | Not possible | One undoable History step |
| Where it docks | The bottom drawer | A side dock (`ToolPlacement.Side`), next to the inspector it complements |

## Going further

- **toast-curves** (`editor/CurveView.axaml`) is a full asset editor in this
  style: a header with a red save button, `EnumBox` and toggle groups in
  cards. It also tracks dirty state, saves on Ctrl+S, and recovers autosaves.
- **mafia-voxels** (`editor/VoxelEditor/`) builds a complete secondary
  workspace with its own hierarchy and a profiled inspector.
- **mafia-physics** (`editor/PhysicsPerfView.axaml`) is the `ToolView` kit in
  use, with live graphs next to tables.
- The editor's own `Resources/` folder has the styles of every control in
  this page, and `Editors/GenericView.axaml` is the data editor most of these
  conventions started in.

@subpage tutorial_editor_ui_kit

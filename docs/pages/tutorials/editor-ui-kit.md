@page tutorial_editor_ui_kit The editor UI kit

@tableofcontents

Everything an extension view can use from the editor, in one place: resources,
style classes, field controls, the tools kit and the modals. It's the
reference for @ref tutorial_editor_ui. Every control here is in the editor
assembly, which `EditorExtension.props` references for you; the source and its
doc comments are in `toast-editor/app/`.

| Namespace in XAML | Holds |
|---|---|
| `xmlns:elements="using:editor.Components.Elements"` | Field controls (`BoolBox`, `DragFloatBox`, ...) and layout helpers. |
| `xmlns:t="using:editor.Tools"` | The tools kit: `ToolView`, tables, graphs, settings rows. |
| `xmlns:lucide="using:Lucide.Avalonia"` | `LucideIcon` with `Kind`, `Size`, `StrokeWidth`. |

## Sizes: CompactStyles

Defined in `Resources/CompactStyles.axaml` and loaded by the editor, so every
extension can use them by key.

| Key | Type | Value | For |
|---|---|---|---|
| `CompactControlHeight` | double | 26 | Buttons, fields and list rows. |
| `CompactFontSize` | double | 13 | Body text. |
| `CompactHeadingSize` | double | 14 | Card titles. |
| `CompactIconSize` | double | 16 | Icons standing alone; 14 inside a 26 px button. |
| `CompactGap` | double | 4 | Spacing between stacked rows. |
| `CompactPanelPadding` | Thickness | 6 | Padding of a panel or card. |
| `CompactFieldPadding` | Thickness | 6,4 | Padding inside a field. |

The same file defines these classes:

| Class | Applies to | Effect |
|---|---|---|
| `compact-text` | `TextBlock` | 13 px text. |
| `compact-control` | `Button`, `ToggleButton`, `TextBox`, `ComboBox`, `NumericUpDown`, `AutoCompleteBox`, `CheckBox` | 26 px tall, compact padding. |
| `compact-small` | `Button`, `ToggleButton`, `TextBox`, `CheckBox` | A smaller variant for secondary controls. |
| `compact-icon` | `Button`, `ToggleButton` | Square, icon centered. Combine with `compact-control`. |
| `compact-menu` | `MenuItem` | Compact context menus. |
| `compact-field` | every `elements:` field control | Sizes the field to the compact row. |
| `compact-array` | `ArrayBox` | Compact rows and add button. |
| `compact-tags` | `LayerTagBox` | Compact tag rows. |

## Colors: EditorColors

Defined in `Resources/EditorColors.axaml` as `SolidColorBrush` resources. The
editor ships only this dark palette.

| Key | Color | Key | Color | Key | Color |
|---|---|---|---|---|---|
| `Bg1` | `#121111` | `Text` | `#fafafa` | `TextMuted` | `#a0a0a0` |
| `Bg2` | `#1f1d1e` | `Bg3` | `#2b2a2a` | `Bg4` | `#383637` |
| `Bg5` | `#454343` | | | | |

| Hue | Plain | `Dark...` | `Bright...` |
|---|---|---|---|
| `Red` | `#ff1659` | `#660923` | `#ff99b6` |
| `Green` | `#00ff40` | `#00661a` | `#99ffb3` |
| `Blue` | `#29adff` | `#104566` | `#99d8ff` |
| `Magenta` | `#ad73ff` | `#452e66` | `#dabfff` |
| `Orange` | `#ffa300` | `#664100` | `#ffaa99` |
| `Yellow` | `#ffec27` | `#665f10` | `#fff799` |
| `Cyan` | `#73ffea` | `#2e665e` | `#b3fff4` |
| `Beige` | `#ffccaa` | `#665244` | `#ffe5d4` |

From code: `EditorColorPalette.Resolve("Bg1")` returns the `Color`. From a
binding: `ResourceBrushConverter` turns a key string into the brush, and an
unknown key gives a transparent brush instead of an exception. The color
pickers in `Color3Box` and `Color4Box` show the same palette as swatches.

## Field controls

All in `editor.Components.Elements`, all with a two-way `Value` by default
unless noted, and all sized by `compact-field`.

| Control | Properties beyond `Value` | Notes |
|---|---|---|
| `BoolBox` | | The inspector's checkbox. |
| `StringBox` | `Wrap` | Shows text until clicked; Enter or focus loss commits, Escape cancels. One binding update per edit. |
| `DragFloatBox`, `DragIntBox` | `Minimum`, `Maximum`, `Unit`, `Decimals`, `CoarseStep`, `FineStep`, `DragSensitivity`; `Step` on the int box | Drag to scrub, click to type. |
| `DragVec2Box`, `DragVec3Box`, `DragVec4Box` | `X`, `Y`, `Z`, `LabelX`... plus the drag box properties | One component per column, axis-colored labels. |
| `SliderBox` | `Minimum`, `Maximum`, `IsInteger`, `Decimals`, `Unit` | For values with a meaningful range. |
| `Color3Box`, `Color4Box` | `R`, `G`, `B` (and alpha), `Decimals`, steps | Swatch plus picker with the editor palette. |
| `EnumBox` | `Options`, `Groups` | Searchable once there are more than 12 options; handles thousands. |
| `AssetBox` | `AssetType`, copy and paste commands | An asset slot with drag and drop and a picker. |
| `NodeBox` | `NodeType`, copy and paste commands | A node reference slot. |
| `ArrayBox` | `Items`, `ItemTemplate`, `CanReorder`, `CanAddRemove`, `AddLabel`, `AddCommand`, row styling | A reorderable list of any field. |
| `LayerTagBox` | `Included`, `Excluded`, `Rows`, `Command` | Layer and tag filters. |

Layout helpers:

| Control | What it does |
|---|---|
| `LabelValueRow` | Exactly two children: label, value. A draggable grip between them; the label width is remembered per field for the project. With any other child count it measures to nothing. |
| `SpanPanel` | `Columns` and `Spacing`: equal columns, used for vector fields and button groups. |
| `AnimatedReveal` | `IsExpanded`: a collapsible section with the editor's animation. |
| `TagStrip` | `Tags`, `RemoveCommand`, `CanRemove`: removable chips. |

## The tools kit

For panels that are mostly live numbers. All in `editor.Tools`; the styles
are in `Resources/ToolStyles.axaml` and only apply inside a `t:ToolView`.

| Piece | What it gives you |
|---|---|
| `ToolView` | The root control; scopes the styles below. |
| `ToolViewModel` | Refreshes every 100 ms, exposes `HasData`, and shows "Waiting for the engine" until the first data arrives. |
| `ToolTabs` | Tabs styled like the editor's. |
| `TextBlock` classes | `muted`, `good`, `warn`, `bad`, `info`, `accent` (colors); `head` (small muted heading), `big` (18 px figure), `word`, `arrow`. |
| `Button.small` | A small inline button. |
| `Grid.share` with a `ProgressBar` | A 14 px share bar with centered text; `ProgressBar.good`, `warn`, `bad`, `info`, `accent` color it. |
| `Table` | Sortable headers, rows with hover, `marked` and `selected` states. |
| `LinePlot`, `Histogram`, `StackedBar` | Graphs. |
| `Settings` | Rows for settings, with a restart marker. |

`mafia-physics/editor/PhysicsPerfView.axaml` uses most of these.

## Modals and pickers

All in `editor.Components.Modals`.

| Type | For |
|---|---|
| `MessageModal` + `ModalConfig(title, text, buttons, icon, OkLabel)` | Questions and confirmations. `ModalButtons.OkOnly`, `OkCancel`, `OkNoCancel`. Show with `ShowDialog<bool?>(owner)`: `true` OK, `false` No, `null` Cancel. |
| `PickerWindow` / `PickerViewModel` | A searchable picker list. |
| `LoaderViewModel` + `LoaderTask` + `SimpleLoaderWindow` | A modal progress window over a list of named steps; the game build uses it. |

## Toolbar styles

`Resources/ToolbarStyles.axaml`, included explicitly where needed
(`<StyleInclude Source="avares://editor/Resources/ToolbarStyles.axaml" />`):
`ToggleButton.tool` (with `red`, `green`, `blue`, `orange`, `purple` for the
checked color), `ToggleButton.snapTool`, `Button.chev`. The curve editor
includes it for its toolbar.

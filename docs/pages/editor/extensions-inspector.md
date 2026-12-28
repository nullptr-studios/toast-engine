@page editor_manual_extensions_inspector Custom property editing

@tableofcontents

"How do I give my field a custom editor?" has a few answers in Toast Engine, depending on
what you're editing and how custom it needs to be. There's no registry where a
extension swaps the widget of one C++ type in the docked Inspector: the Inspector
picks widgets from the field's type and its reflection attributes, and that set is
fixed. An extension can add a control next to a field, but not replace its widget.
What you can do instead covers almost every case, from one attribute to
a whole inspector of your own:

| You want | Use | Code in |
|---|---|---|
| a slider, a unit, a color picker, a dropdown, a layer grid, a read-only field | [reflection attributes](#editor_inspector_attrs) | C++ |
| a dropdown whose choices depend on the node (bone names, animations) | [`Options`](#editor_inspector_options) + `inspectorOptions` | C++ |
| a button that runs C++ | [`Button`](#editor_inspector_buttons) on a reflected method | C++ |
| a button that opens your editor UI | [`Button` + `EditorAction`](#editor_inspector_buttons) + `AddEditorAction` | C++ and C# |
| an asset field that takes a second asset type | [`AddAssetCompatibility`](#editor_inspector_compat) | C# |
| a small control next to fields, or fields locked for a while | [`AddFieldAccessory`, `AddFieldLock`](#editor_inspector_accessories) | C# |
| a data file whose form changes with its values | [a schema](#editor_inspector_schemas), or `AddDynamicSchema` | JSON / C# |
| a specialized widget in a data file | [`x-toast-widget`](#editor_inspector_schemas) | JSON |
| a different layout of the Inspector for some node types, in your own tool | [an `InspectorProfile`](#editor_inspector_profile) | C# |
| something else entirely | [your own controls](#editor_inspector_own) | C# |

@anchor editor_inspector_attrs
## Reflection attributes

The Inspector builds a row per reflected field, and the widget comes from the
field's type, adjusted by attributes in the `[[Reflect, ...]]` list:

```cpp
class Lamp : public toast::Node3D {
    [[Reflect, Name("Brightness"), Slider(0, 20), Unit("lm")]]
    float m_intensity = 5.0f;

    [[Reflect, Color]]
    glm::vec3 m_tint {1.0f};

    [[Reflect, Enum("Point", "Spot", "Area")]]
    int m_shape = 0;

    [[Reflect, ReadOnly]]
    int m_bake_version = 0;
};
```

@image html editor_inspector_attrs.svg "The Lamp above in the Inspector: Slider with the lm unit (1), Color (2), Enum as a dropdown (3), and the ReadOnly number (4), which is plain text and can't be clicked"

| Attribute | On | Effect in the Inspector |
|---|---|---|
| `Name("Text")` | any | row label (default: the field name turned into words, `m_max_speed` becomes "Max speed") |
| `Unit("m")` | numbers, vectors | suffix in the box |
| `Range(min, max)` | numbers | clamps typing and scrubbing |
| `Slider(min, max)` | numbers | the same bounds, drawn as a filled bar you drag |
| `Color` | `vec3`, `vec4` | color swatch and picker (RGB or RGBA) |
| `Enum("A", "B", ...)` | integers | dropdown; the value stored is the index |
| `Options` | strings | dropdown filled by the node at runtime (below) |
| `Layers("partner")`, `LayersExcluded` | integers | the physics layer grid, editing an included mask and its excluded partner together |
| `ReadOnly` or `InspectorNoModify` | any | shown, not editable |
| `Hidden` | any | not shown, still saved |
| `Group("Physics")` | any | puts the row in a named group in its class card |

The full attribute list, including the ones that affect saving and Lua, is in
@ref manual_reflection. Attributes cost nothing at runtime; they're read by the
reflection generator at build time.

@anchor editor_inspector_options
### Dropdowns filled at runtime

`Enum` is fixed at compile time. For choices that depend on the node, like the
animations in the model an `AnimationPlayer` points at, put `Options` on a
`std::string` field and override `inspectorOptions` on the node:

```cpp
class AnimationPlayer : public toast::Node {
    [[Reflect, Name("Autoplay"), Options]]
    std::string m_autoplay;

    auto inspectorOptions(std::string_view field_name) -> std::vector<std::string> override {
        if (field_name == "m_autoplay") return animationNames();
        return {};
    }
};
```

The options travel with the values the engine streams for the selected node
(about 12 times a second), so the list follows the node's state while you watch.

@anchor editor_inspector_buttons
## Buttons

`Button` on a reflected method puts a button at the end of the class card.
Clicking it calls the method on the tick thread, as a "Function invoked" step in
the undo history:

```cpp
[[Reflect, Button("Rebuild collision")]]
void rebuildCollision();
```

To open *editor* UI from a button, add `EditorAction("id")`. The button then
doesn't call the method; it runs the C# handler an extension registered under that id.
mafia-voxels' voxel nodes have:

```cpp
// mafia-voxels/src/voxel/nodes/voxel_node.hpp
[[Reflect, Button("Edit Voxel"), EditorAction("voxel_editor.open")]]
void editVoxel() { }
```

and its extension opens the Voxel Editor window from it:

```cs
host.AddEditorAction("voxel_editor.open", OpenAsync);

private static async Task OpenAsync(HierarchyElement node) {
    // node.Uid, node.Name, node.Type identify the selected node
}
```

@image html editor_inspector_button.svg "A VoxelNode card with its Edit Voxel button at the bottom"

The handler is awaited without blocking the UI. A built-in action with the same id
wins over an extension's. Exceptions are logged. If no extension registered the id
(the extension's editor extension failed to build, say), the click does nothing.

@anchor editor_inspector_compat
## Asset fields that take more than one type

An asset field accepts assets of its own type, from the picker and by drag and
drop. `AddAssetCompatibility(slotType, acceptedType)` widens that. mafia-voxels
lets voxel model slots take a prefab too:

```cs
// a voxel model slot also takes a prefab
host.AddAssetCompatibility("voxel_model", "node");
```

The C++ side has to cope with getting the other type, of course.

@anchor editor_inspector_accessories
## A control next to a field

`AddFieldAccessory` adds a small control to the right of any field or array
element, in the docked Inspector too, and `AddFieldLock` makes fields read-only
for a while. toast-animative's keyframe buttons are made with them. See
@ref editor_manual_extensions_tools for an example.

@anchor editor_inspector_schemas
## Data files: schemas

Data assets (`.toml`) are edited in the Data Editor, and their form comes from a
JSON schema. Schemas get you everything the Inspector has (units, ranges,
dropdowns, asset and node slots, colors, nested structs, arrays) plus fields that
only show for some values of another field. The schema format and its `x-toast-*`
keys are on @ref manual_data_schemas; the Data Editor itself on
@ref editor_manual_tools.

Two extension points live there:

**Custom widgets.** `"x-toast-widget": "<name>"` on a property swaps its editor
for a named one. The editor has one built in, `color_wheels`, which edits a color
grading struct (lift, gamma, gain) as three color wheels:

```json
"color_grading": { "x-toast-type": "color_grading", "x-toast-widget": "color_wheels" }
```

There's no way for an extension to register more widget names yet.

**Dynamic schemas.** When the form should depend on the file's content, register
an `IDynamicSchema`. The Data Editor asks it for the schema instead of using a
fixed one, and asks again whenever the trigger field changes:

```cs
public sealed class MaterialSchema : IDynamicSchema {
    public IReadOnlyList<string> AssetTypes => ["material", "material_instance"];
    public string Label(string assetType) => "(shader reflection)";   // shown as the schema name
    public string TriggerField(string assetType) => assetType == "material_instance" ? "material" : "shaders";
    public string Build(string assetType, TomlTable values) { /* JSON schema text */ }
    public TomlTable? ToSave(string assetType, TomlTable values) { /* optional rewrite before saving */ }
}

host.AddDynamicSchema(new MaterialSchema());
```

mafia-voxels' material schema reads the parameters out of the chosen shaders, so
picking a different shader shows that shader's parameters, with the right types
and defaults. Its source is `mafia-voxels/editor/Assets/MaterialSchemaGenerator.cs`.

@image html editor_inspector_dynamic_schema.svg "A mafia-voxels material in the Data Editor. (1) The schema label comes from the dynamic schema's Label: (shader reflection). (2) shaders, the trigger field; changing it rebuilds the form. (3) Parameters read from the mesh shader, with its types and defaults. (4) One card per texture slot in the shader, Albedo first"

@anchor editor_inspector_profile
## Your own inspector layout

If your extension has its own tool with its own hierarchy (a sub-editor, like the
Voxel Editor), you can host the editor's Inspector in it and change how it
groups fields. `InspectorViewModel` takes the `HierarchyViewModel` to follow, and an
`InspectorProfile` that replaces the class cards for the node types you choose:

```cs
Hierarchy = new HierarchyViewModel(() => Workspace) { Id = "VoxelHierarchy", Title = "Volumes" };
Inspector = new InspectorViewModel(Hierarchy) {
    Id = "VoxelInspector", Title = "Inspector",
    Profile = new InspectorProfile(SectionsFor, FirstScriptOnly: true)
};

private static IReadOnlyList<InspectorSection>? SectionsFor(string type) => type switch {
    "FillVolume" or "PaintVolume" => [
        new InspectorSection("Volume", "Green", "BoxMesh", ["position", "size", "mode", "match_id"]),
        new InspectorSection("Script", "Magenta", "Circle", ["m_shape_script"])
    ],
    _ => null   // null: normal class cards
};
```

and in the view:

```xml
<ws:InspectorView DataContext="{Binding Inspector}" />
```

| Piece | Meaning |
|---|---|
| `InspectorSection(Title, ColorKey, Icon, Fields)` | one card and the fields it shows, in order. The card is drawn plain, with no border or title bar, so `Title`, `ColorKey` and `Icon` don't show; `Title` keys the card's saved fold state |
| `Fields` entries | field names as reflected, or `"group:<name>"` for every field of a `Group` |
| `InspectorProfile(SectionsFor, FirstScriptOnly)` | `SectionsFor(type)` returns the cards for a node type, or null for the normal layout; `FirstScriptOnly` hides every script card after the first |

Fields you don't list aren't shown. The inspector header (name, type, enabled) is
hidden when a profile is set, since a sub-editor usually shows those elsewhere.
The cards are plain too: the sections and the script card run together as one
short list of fields, which suits a small tool window. Everything else (editing, undo, copy and paste, multi-selection) works as in the
main Inspector.

@image html editor_inspector_profile.svg "The Voxel Editor's inspector on a FillVolume. (1) Floor, picked in the Voxel Editor's own hierarchy. (2) The Volume section: position, size, mode and match_id, in that order, with no header. (3) The Script section, m_shape_script. (4) The variables of that script; FirstScriptOnly hides any further script cards"

The same `HierarchyViewModel` has two hooks for its row menu, `CanContextBake` and
`ContextBake`, which add a "Bake" item; the Voxel Editor uses them.

\note `InspectorProfile` and `InspectorSection` are left out of the generated C#
reference (Doxygen can't read positional records), so this page is their
documentation. The main window's Inspector has no profile and extensions can't set
one on it.

@anchor editor_inspector_own
## Your own controls

When none of that fits, build the UI yourself in a tool, using the editor's own
field controls (`DragFloatBox`, `AssetBox`, `EnumBox`... listed on
@ref editor_manual_extensions_tools) so it looks native, and send the values to the
engine with an event or an exported function (@ref editor_manual_extensions). The
Haptics Editor and the Curve Editor both work this way: their assets are edited in
a purpose-built view, not in the Inspector.

Edits that should be undoable in a scene must go through the workspace, either as
a normal field change event or by recording a step from C++
(`editor::IWorkspace::record`, @ref editor_extensions_cpp).

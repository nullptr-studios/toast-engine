@page editor_manual_tools Panels, editors and building the game

@tableofcontents

This page covers what's left after the scene tools: the panels in the Tools menu
you haven't met yet, the two editors for data files, the panels extensions add, the
Build menu (including building a shippable game), and Help.

## The Tools menu

Every dockable panel is in **Tools**. Picking one that's closed opens it where it
was last docked; picking one that's open brings it to the front.

| Item | Panel | Covered on |
|---|---|---|
| Hierarchy | the open scene's node tree | @ref editor_manual_workspace |
| Inspector | the selected node's fields | @ref editor_manual_workspace |
| Signals | signal connections of the selected node | @ref editor_manual_workspace |
| History | the revision graph | @ref editor_manual_history |
| Locks | git-lfs locks (grayed out without git) | @ref editor_manual_git |
| Data Editor | one data file at a time | below |
| Schema Editor | one schema at a time | below |
| Logs | every log line | @ref editor_manual_logs |
| *(extension tools)* | one entry per tool a loaded editor extension adds | below |

Extension entries come after a separator, with the tool's icon. They appear and
disappear as extensions load, reload and unload; you don't restart for them.

## The Data Editor

Data assets are TOML files that hold settings for your game: a weapon's stats, a
level's spawn table, a dialogue line. The Data Editor edits one at a time as a
form. Double-click a data file in the Asset Browser to open it; with nothing open
it says "No file open" and "Double-click an asset in the Asset Browser".

@image html editor_tools_data_editor.svg "Rifle.toml in the Data Editor, laid out by weapon.schema: the schema picker on top, unit fields, enum dropdowns and the nested Attack struct"

The fields it shows come from the first of these that applies:

1. An extension's **dynamic schema** for that asset type. mafia-voxels builds the
   material form this way, and changes which fields show when you switch the
   material's shading model.
2. The asset type's own **fixed schema**. Haptic effects use
   `core://schemas/haptic.schema.json`; the schema picker is locked then.
3. A **schema you pick** with the schema picker, saved in the file as
   `schema = "<uid>"`.
4. **No schema**: one field per TOML key, with types guessed from the values.
   "Add Field" adds a key.

A schema gives you proper widgets: number boxes with units, dropdowns for enums,
asset and node slots that only accept the right type, color pickers, nested
structs and arrays, and fields that only show for some values of another field.
How to write one is on @ref manual_data_schemas.

**Save** writes the file (it goes through the git lock check like a scene does).
Only the fields currently visible are written, so switching a variant and saving
drops the fields of the old variant. Project settings files opened here are
merged over the existing file instead, so keys the editor doesn't know survive.

\note Ctrl+S only saves the active scene tab. Use the Save button in the Data
Editor.

## The Schema Editor

The Schema Editor is a form for `.schema.json` files, so you don't have to write
JSON schema by hand. It has two tabs: **Fields** (the properties of the root
object) and **Types** (reusable structs and enums the fields can use). Each
property has a name, a type and its options; "Advanced" shows the rarer ones.
"Add Property", "Add Field" and "Add Type" add rows; "Root Discriminator" picks the
enum field that decides which variant's fields show. With nothing open it says
"No schema file open".

@image html editor_tools_schema_editor.svg "weapon.schema.json in the Schema Editor, on the Types page with Advanced ticked: the attack type and its mode enum, expanded"

Every data file using the schema picks up the change the next time it opens in the
Data Editor. The full schema format, and the `x-toast-*` keys this editor writes,
are on @ref manual_data_schemas.

## Panels from extensions

Editor extensions add their own tools. Some are dock panels, some open as their own
window. The ones in our own extensions:

| Tool | From | Opens as | What for |
|---|---|---|---|
| Physics profiler | mafia-physics | side panel | solver phase timings, islands, bodies, contacts, joints, sleep |
| Graphics profiler | mafia-voxels | side panel | CPU and GPU time per render pass, GPU memory, shadows, quality |
| Palette Editor | mafia-voxels | drawer tab | voxel palettes |
| Voxel Editor | mafia-voxels | its own window | sculpting voxel models |
| Curve Editor | toast-curves | drawer tab | curve assets, see @ref editor_ext_curves |
| Haptics Editor | toast-input | drawer tab | haptic effect assets, see @ref editor_ext_input |
| Table Editor | mafia-ui | drawer tab | translation tables, see `docs/table-editor.md` in its repository |

@image html editor_tools_profiler.svg "The Physics profiler while Coin Rush plays: stats on top, the plot, then the Phases tab"

The profilers show "Waiting for the engine" until the engine has sent data, and
only collect while they're open, so a closed profiler costs nothing. Writing a
tool of your own is on @ref editor_manual_extensions.

## The Build menu

| Item | Shortcut | Does |
|---|---|---|
| Play | F5 | @ref editor_manual_play |
| Simulate | Shift+F5 | @ref editor_manual_play |
| Play in player | F6 | @ref editor_manual_play |
| Recompile extensions | F7 | rebuilds and hot-reloads every extension |
| Build project (development, RelWithDebInfo) | F8 | "Optimized build with the dev tools, Tracy and full symbols" |
| Build project (release) | Ctrl+F8 | "Maximum optimization, no dev tools or Tracy" |
| Clean baked lighting cache | | deletes lighting bakes of nodes that no longer exist |

### Recompile extensions (F7)

F7 rebuilds every extension in the project, your game included, with xmake, and
hot-reloads the ones that changed into the running engine without closing the
project. If a game is playing, the editor first pauses it ("Wait for the game to
hold") so nothing runs while code is swapped. The C# editor extensions of the
rebuilt extensions are rebuilt and reloaded right after. Extensions built from a local folder
also rebuild on their own when you save a source file; see
@ref editor_manual_settings_extensions.

### Building the game (F8, Ctrl+F8)

The two Build project items turn your project into a folder you can zip and give
to players. If any tab has unsaved changes you're asked first: "The build packs
the files on disk, so unsaved changes won't be included. Save everything before
building?" (**Save All** or carry on).

@image html editor_tools_build_loader.svg "A release build of the Sentries project. Step 6 baked and packed assets:// (1), and the packer reported its file count and compression (2); step 7 is packing core:// (3). The bar (4) counts steps, not bytes"

The build runs these steps behind a progress window, writing to `<project>/build`:

@htmlonly
<pre class="mermaid">
flowchart TD
  A[clean the output<br/>keeps saveData/] --> B[copy the engine<br/>player, engine library]
  B --> C[copy the extensions<br/>enabled ones only]
  C --> D[bake configs<br/>config/ into configs.pak]
  D --> E[copy baked lighting and shaders]
  E --> F["bake & pack each database<br/>assets.pak, ..."]
  F --> G["bake & pack core://"]
  G --> H[write game.db]
</pre>
@endhtmlonly

| | Development (F8) | Release (Ctrl+F8) |
|---|---|---|
| Build type | RelWithDebInfo | Release |
| `.pdb` symbol files | kept | dropped |
| Debugger (@ref tools_toast_dap_packaged) | can attach | can't |
| Dev tools (console, debug draw...) | in | out |
| Tracy profiler | in | out |
| Use it for | testers, profiling, crash reports with symbols | what you ship |

"Bake" means each node file is converted from the editable format to the compact
binary one the player loads. The editor's own tools (`packer`, `pack_viewer` and
friends) aren't copied. It needs a full SDK, with the player and packer: with a
runtime-only SDK the build stops and the log says "the SDK ... has no player or
packer, pick a full SDK in Manage SDKs". Run the result by starting the player in
`build/`.

Everything about shipping (what's in the folder, icons, saves, the player's
command line, Steam) is on @ref tutorial_shipping, and the packer itself on
@ref tools_packer.

### Clean baked lighting cache

Reflection probes and irradiance volumes are baked into `.toast/` and keyed by
node. When you delete those nodes, the bakes stay. This item finds bakes whose node
no longer exists in any file of the project and offers to delete them: "Found 3
reflection probes and 1 irradiance volume with no node in this project, using
48 MB." If you later restore such a node from git, it has to be baked again.

## The Window and Help menus

**Window** has Minimize, Maximize and Restore, then the saved layouts
(@ref editor_manual_workspace).

**Help**:

| Item | Opens |
|---|---|
| Documentation (F1) | these docs, at docs.nullptr.es |
| Github repository | the engine's repository |
| Github project | the engine's project board |
| Report Bug | the bug tracking board |
| About | the About window |

\note **Toast Engine > Toast Engine settings** and **Search for updates...** are grayed
out; they're placeholders. Update checks happen on the start window
(@ref editor_manual_start).

Next: @ref editor_manual_extensions.

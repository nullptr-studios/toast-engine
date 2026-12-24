@page start_assets Assets and data

@tableofcontents

An asset is a file the engine knows by an id instead of by its path. A level, a
Lua script, a table of enemy stats, a texture: on disk each one is an ordinary
file with a small `.meta` file next to it, and that `.meta` is what makes it an
asset. Your code asks for "asset `ZkyT_JXuQfI`" or "`assets://enemies/grunt.toml`",
and the asset system finds the file and runs the right loader. What you get back
is a handle to the cached result.

This page covers the parts you'll touch on day one. @ref manual_assets has the
rest.

## The .meta file

The editor writes a `.meta` the moment a file shows up in the Asset Browser. A
real one looks like this:

```toml
uid = "ZkyT_JXuQfI"
type = "data"
created_at = "2026-11-13T13:24:00.0000000Z"
modified_at = "2026-11-19T22:04:37.4469824Z"
```

Two keys matter to the engine. `uid` is a 64-bit id written as 11 characters.
It's assigned once and never changes. `type` picks the loader. Everything that points
at an asset (a prefab field, a data table, an Inspector slot) stores the UID.
Rename a file or move it to another folder in the Asset Browser, and nothing
breaks.

Two habits keep this working. Move and rename assets inside the editor, not in
Explorer, so the `.meta` travels with its file. And don't copy a file together
with its `.meta` into another folder by hand: you'd get two assets with one UID,
and whichever the database sees last wins. The Asset Browser's copy and paste
gives the copy a fresh UID for exactly that reason.

## How a file becomes a handle

@dot
digraph asset_flow {
  rankdir=LR; newrank=true;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=10];
  edge [color="#888888", fontcolor="#aaaaaa", fontname=Helvetica, fontsize=9];
  art     [label="artwork/hero.fbx\n(source file)"];
  imp     [label="importer\n(from an extension)", fillcolor="#3a3a3a"];
  written [label="hand-made files\n.lua  .toml  .tnode"];
  asset   [label="assets/hero.tmesh\n+ hero.tmesh.meta", color="#E5322D"];
  db      [label="manifest\ncache://assets.db\n(game.db when shipped)"];
  load    [label="assets::load()\ntoast.load()", fillcolor="#3a3a3a"];
  handle  [label="Handle<T>\n(cached, ref-counted)", color="#E5322D"];
  art -> imp [label="Import"];
  imp -> asset [label="writes"];
  written -> asset [label="editor adds\nthe .meta"];
  asset -> db [label="editor indexes\nuid, type, path"];
  db -> load [label="UID or URI"];
  load -> handle [label="first call loads,\nlater calls share"];
}
@enddot

Some assets you write by hand: scripts, data tables, scenes. Others start as
source art (a model, an image, a sound) that lives in the project's `artwork/`
folder and goes through an *importer*, which writes the asset the engine
actually loads. Importers come from extensions; the engine itself has none for
meshes or textures. Drop a file the project's importers understand onto the
Asset Browser and the editor opens a small import window with the importer's
settings. **Reimport** runs it again later from the same source file and keeps
UIDs intact, so references survive.

The engine never walks your folders looking for files. It reads a manifest:
one row per asset, holding its UID, its type, its path. In the editor that's the SQLite
file `cache://assets.db`, kept in sync with the `.meta` files. A shipped game
reads `game.db` instead (see @ref start_shipping). That's why a file you create
outside the editor, with a script say, can't be loaded until the editor has
noticed it and rebuilt the database.

## Addresses: URIs

Paths inside the engine are virtual, written `scheme://path`. The ones you'll
type most:

| URI | Points at | What's there |
|---|---|---|
| `assets://levels/intro.tnode` | `<project>/assets/` | Your content |
| `core://Toast Input/...` | an extension's `assets/` folder | Content that ships with an extension, read-only in the Asset Browser |
| `config://time.toml` | `<project>/config/` | Project settings (@ref start_settings) |
| `artwork://hero.fbx` | `<project>/artwork/` | Source art for importers |
| `cache://` | `<project>/.toast/cache/` | Editor cache, including `assets.db` |
| `saved://` | the per-user save folder | Saves and personal settings |

`assets` is only the default content folder. The project setting
`project.databases` is a list, and every name in it becomes its own scheme backed
by a folder of that name, so a project with `databases = ['assets', 'demos']`
also has `demos://`. Each one becomes its own pak when you ship.

`core://` paths use the extension's display name from its manifest. Spaces and
capitals are part of the name. URIs are matched exactly, so `core://Mafia Voxels/demo/voxel_demo.tnode`
works and `core://mafia voxels/...` doesn't. Wherever you type a URI as text,
in the console or a config file, put quotes around it when it has a space.

## The Asset Browser

Hold **Space** to open the drawer (Ctrl+Space pins it) and the Asset Browser is
the first tab. It shows every content folder of the project plus the `core://`
folders of the engine and your extensions.

@image html start_assets_browser.svg "The Asset Browser pinned open on assets/enemies: a script, a schema, a data table and a mesh. (1) The folder tree, your content folders first and the core:// folders of the engine and extensions under them. (2) New, Folder and Import. (3) The search box, which also takes Type= and Tag= filters. (4) Each card's type chip, DATA here"

Right-click empty space for **New** to make a node, a script, a material or a
data asset; extensions add submenus of their own. Drag files from Explorer onto it to
import them. Drag an asset onto a field in the Inspector to assign it. Search
takes plain words or filters like `Type=Script`. @ref editor_manual_assets covers
the rest, from tags to reimporting.

## Asset types

Every asset has a type, and the type decides which loader reads the file. It
also decides what hot reload does when the file changes. The engine registers only a few
itself:

| Type id | Files | What it is |
|---|---|---|
| `node` | `.tnode` | A prefab: any saved node tree, levels included. Text in the project, baked to binary when you ship |
| `script` | `.lua` | A Lua script you attach to nodes |
| `data` | `.toml` | A data table, checked against a schema |
| `schema` | `.schema.json` | The shape of a data table |

Everything else comes from extensions. The curves extension adds `.tcurve`;
toast-input adds input actions (`.taction`) and layouts; the voxel renderer adds
meshes, materials, textures, skeletons...; the FMOD extension adds audio banks and
events. An extension declares a type by tagging a C++ class with
`[[ToastAsset(...)]]`, and the reflection generator writes the registration.
@ref tutorial_asset_type builds one from scratch.

## Loading from Lua

Most of the time a script doesn't load anything by name. It declares a slot and
you pick the asset in the Inspector. The slot is filled before the script's
first callback runs:

```lua
---@class Grunt : Node3D
local M = {}

M.stats = Schemas.EnemyStats   -- an Inspector slot for a data asset of that schema

function M:init()
    if not self.stats:hasValue() then
        warn("Grunt has no stats asset")
        return
    end
    self._health = self.stats.max_health
    self._speed = self.stats.speed
end

return M
```

That's the version to prefer. A slot stores the UID, so it survives the file
being renamed or moved. A path written in code breaks quietly the day someone
tidies up a folder.

When you do need to load by path, `toast.load(uri)` gives you the same kind of
handle:

```lua
local jump = toast.load("assets://curves/jump.tcurve")
if jump:hasValue() then
    local height = jump:eval1D(0.5)
end
```

A missing asset doesn't raise an error. You get an empty handle, and
`hasValue()` returns `false`. Handles also have `path()`, `uid()` and `type()`,
and data assets read like tables (`stats.max_health`).
@ref scripting_nodes_assets covers the details.

## Loading from C++

```cpp
#include <toast/assets/assets.hpp>
#include <toast/assets/data.hpp>

auto tuning = assets::load<assets::Data>("assets://tuning/player.toml");
if (!tuning.hasValue()) {
	return;    // the log says why
}
const f32 speed = (*tuning)["speed"].as<f32>();
```

`assets::load()` takes a URI or a UID. The first call reads the file and runs
the loader; every later call returns the same cached object. A failure logs the
reason and returns an empty handle; it never throws. The `<T>` is a cast, not a
check, so if the UID comes from somewhere you don't control, look at
`assets::typeOf(uid)` first.

On a node, you rarely call `load()` at all. Make the handle a reflected field
and the engine loads it for you. The prefab stores its UID, and the Inspector
shows an asset picker for it:

```cpp
class [[ToastNode]] GAME_API Door : public toast::Node3D {
	[[Reflect]] assets::Handle<assets::Data> m_tuning;
};
```

`assets::Handle<T>` is reference-counted. While anything holds one, the asset
stays loaded. When nothing does, it's freed on the next sweep, every
`assets.unload.interval` seconds (30 by default).

\hood
Loading holds one mutex from start to finish. That covers reading and parsing
the file, so two threads never build the same asset twice. The flip side is that a big file
blocks every other load until it's done. Load what you need up front, not in a
hot loop on a worker thread. @ref manual_assets explains handles that outlive an
extension unload and how hot reload swaps objects.
\endhood

## Data assets and schemas

Gameplay numbers (weapon damage, enemy health, how long a power-up lasts) belong
in files a designer can change without a rebuild. Toast Engine does that with two
kinds of asset that work as a pair.

A **schema** (`.schema.json`) is JSON Schema with a few `x-toast-*` keys. It
lists each field's type and default, plus optional limits:

```json
{
  "title": "EnemyStats",
  "properties": {
    "max_health": { "x-toast-type": "int",   "default": 100, "minimum": 1 },
    "speed":      { "x-toast-type": "float", "default": 3.0, "minimum": 0, "x-toast-unit": "m/s" },
    "tint":       { "x-toast-type": "color3" }
  }
}
```

A **data asset** (`.toml`) names its schema by UID and fills in values:

```toml
schema = "DcXGbn1wQ4w"
max_health = 120
speed = 3.5
tint = [1.0, 0.2, 0.2]
```

You don't write the `schema` line yourself. Make the file with **New > Data**
and pick the schema. The editor writes the line for you and gives you a form,
with sliders and color pickers. On load the schema shapes the result: missing keys get their
defaults, numbers are clamped to `minimum` and `maximum`, and a value of the
wrong type logs a warning and falls back to zero for that one field rather than
failing the whole asset.

@image html start_assets_data_form.svg "grunt.toml in the Data Editor. (1) The schema picker, set to enemy_stats.schema. (2) max_health, an int, shown as Max Health. (3) speed with the m/s unit from x-toast-unit. (4) The color picker that opens from the tint swatch"

Each schema also becomes a name for Lua. `enemy_stats.schema.json` turns into
`Schemas.EnemyStats`, which is what the script above used as its slot, and the
editor writes autocomplete stubs for it so `self.stats.` completes the field
names.

Two things catch people when the editor saves a data file: keys come out in
alphabetical order, and comments you wrote by hand are gone. If you keep a data
file by hand, keep saving it by hand. @ref manual_data_schemas has every
`x-toast-*` key. It also covers nested definitions and variants.

## Hot reload

Save an asset while the editor is open and the running engine picks it up
within a second (`assets.hot_reload.interval`). A script's nodes rebuild their
script state, a prefab's instances are rebuilt, and a data table changes in
place, so every handle to it sees the new values. A reload that fails (a syntax
error, a half-saved file) logs the problem and keeps the old version.

Hot reload pauses while a game is playing in the editor. Stop the game and the
changes catch up. It never runs in a shipped game.

## Where to go next

- @ref manual_assets covers the manifest, handle callbacks, reload policies, freeing and
  unloading with extensions.
- @ref manual_data_schemas covers the full schema format, reading `DataValue` from C++,
  typed data assets in extensions.
- @ref scripting_nodes_assets covers every way a script gets and uses an asset handle.
- @ref editor_manual_assets covers the Asset Browser, importing and reimporting.
- @ref tutorial_asset_type covers your own asset type, editor side included.

Next: @ref start_settings

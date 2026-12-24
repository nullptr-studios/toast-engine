@page tutorial_asset_type 3. A new asset type

@tableofcontents

An asset type teaches the engine to load a file format, and teaches the editor
to show it, create it and import it. This tutorial adds **palettes**: a small
text format for a list of colors, an importer that turns the `.hex` files you
download from [Lospec](https://lospec.com/palette-list) into palettes, a
thumbnail that shows the colors in the asset browser, live reload when you
edit one, and Lua methods so a script can ask a palette for its fifth color.

The finished extension is `docs/examples/asset_type/`. It's built the same way as
the one in @ref tutorial_engine_extension, so do that first if you haven't; this
page only explains what's new.

@image html tutorial_asset_browser_palettes.svg "Three imported palettes in assets/palettes. (1) Their thumbnails, one stripe per swatch, drawn by Palette::thumbnail; sunset was imported with Sort by lightness, so it runs dark to light. (2) The PALETTE chip, from Name and Color. (3) The Art submenu, from Category. (4) Palette, which makes an empty .cpal. arena, on the left, is the voxel palette Coin Rush already had"

## How an asset gets from disk to your code

Assets are files the engine loads by URI (`assets://palettes/sunset.cpal`) or by
the uid in their `.meta` file. Each file extension belongs to one asset type,
and each type has a set of functions the engine and editor call:

\htmlonly
<pre class="mermaid">
flowchart LR
  src[sunset.hex in artwork/] -- import --> file[sunset.cpal in assets/]
  new[Asset browser: New Palette] -- create --> file
  file -- load --> obj[Palette object in memory]
  file -- thumbnail --> png[.toast/thumbnails/uid.png]
  file -. changed on disk .-> rl[reload in place]
  rl --> obj
  obj --> h1[Handle on a node field]
  obj --> h2[Asset in a Lua script]
  obj --> h3[assets::load in C++]
</pre>
\endhtmlonly

You write each of those functions as a static (or member) function with a
fixed name on your asset class, put a `[[ToastAsset(...)]]` attribute on the
class, and the reflection generator finds them by name and registers the type
when your extension loads. Leave one out and that feature is simply missing: no
`import` means no importer, no `thumbnail` means the browser shows the type's
icon.

| Function | Signature | Gives you |
|---|---|---|
| `load` | `static auto load(std::vector<u8> bytes) -> std::unique_ptr<T>` | The type, loadable by URI and uid. Required. |
| `reload` | `void reload(std::vector<u8> bytes)` | Live reload that keeps every handle pointing at the same object |
| `create` | `static auto create() -> std::vector<u8>` | An entry in the asset browser's New menu |
| `import` | `static auto import(assets::ImportContext&, const ImportSettings&) -> assets::ImportResult` | An importer for the `Sources(...)` extensions |
| `thumbnail` | `static auto thumbnail(assets::ThumbnailContext&) -> bool` | A picture in the asset browser |

## Step 1: the extension

A new extension folder, `palettes`, with the same three files as the Hitches
extension. The manifest:

@include asset_type/palettes.toast

and `xmake.lua` with one target using `toast.extension`, exactly as in
@ref tutorial_engine_extension. The extension class itself comes last (step 7),
because the asset type doesn't need it: the type registers itself.

## Step 2: the class

`src/palettes/palette.hpp`:

@snippet asset_type/src/palettes/palette.hpp class

The class derives from `assets::Asset`, carries the export macro
`PALETTES_API` (the generated registration code needs to see it), and holds the
parsed colors. Asset objects are shared: everything that loads the same file
gets the same `Palette`, kept alive by reference-counted handles, so treat
loaded assets as read-only outside `reload`.

`type()` returns the type id. The generator picks the id from the class name in
snake_case (`Palette` becomes `palette`) unless you give `Type("...")`, and
`type()` must return the same string. The engine uses it to look up the type
for a loaded object, so a mismatch shows up as handles that refuse to cast.

The attribute takes these options. Everything but `Extension` is optional:

| Option | Default | What it does |
|---|---|---|
| `Extension(".cpal")` | required | File extensions of the asset itself. Several allowed. |
| `Sources(".hex")` | none | Source file extensions the importer accepts |
| `Outputs("palette")` | the type id | Types the importer may write, for the editor's reimport matching |
| `Type("palette")` | snake_case of the class name | The type id |
| `Name("Palette")` | the class name | Display name in menus and the inspector |
| `Icon("palette")` | | A [Lucide](https://lucide.dev/icons/) icon name for the asset browser |
| `Color("Magenta")` | | Color of the icon and type chip |
| `Chip("PAL")` | | Short label on the tile's type chip |
| `Category("Art")` | | The New menu submenu this type is listed under |
| `Loader(raw)` | `raw` | `raw` hands you bytes; `toml` hands you a parsed `toml::table`; `schema_toml` a table plus its schema |
| `Reload(in_place)` | `in_place` if `reload()` exists, else `replace` | How a changed file is picked up (step 4) |
| `LuaName("Palette")` | the class name | The class name in the Lua stubs |
| `Editor("...")` | `schema` for `schema_toml`, else `generic` | Which editor opens on double-click |
| `Schema("core://...")` | | The JSON schema of a TOML-based type |
| `Creatable` | set if `create()` exists | Lists the type in New even without `create()` (writes an empty file) |
| `ReadOnly` | off | The editor won't offer to edit it |

\note With `Loader(raw)` and no `Editor(...)`, double-clicking a palette opens
nothing: the editor only has a built-in editor for TOML-based types. Open the
`.cpal` in your text editor instead; step 4 makes the change show up live. A
custom editor is a C# extension, which is @ref tutorial_editor_tool.

### The file format

Keep your own formats boring. `.cpal` is text: one color per line as
`#rrggbb`, an optional name after it, `;` for comments. This is the palette the
extension ships:

@include asset_type/assets/palettes/sweetie.cpal

Pick an extension nobody else uses. The editor decides a new file's type from
its extension, so two loaded types claiming the same one make that ambiguous.
The type id has the same rule, enforced: a second module registering an id
that's taken gets "Asset type 'palette' is registered by two modules (...),
the last one wins". This is why the tutorial uses `.cpal` and not `.tpal`, which
mafia-voxels already uses for its voxel palettes. A text format diffs well in
git, merges by hand, and is easy to write from any tool. Go binary when the data is big (meshes, voxels) and keep a version
number in the header when you do.

## Step 3: loading

`src/palettes/palette.cpp`. The parser is ordinary C++, written so a bad line is
skipped with a warning instead of failing the whole file:

@snippet asset_type/src/palettes/palette.cpp parse_hex

@snippet asset_type/src/palettes/palette.cpp parse

`load` gets the file's bytes and returns a new object:

@snippet asset_type/src/palettes/palette.cpp load

`load` can be called from any thread (assets load in the background while a
scene loads), so it mustn't touch the world or other main-thread state. It
should also never throw for bad content: return an object with what you could
read, and warn. A null return counts as a failed load and gives every caller an
empty handle.

## Step 4: reloading

With `reload` declared, the type's reload policy is `in_place`: when the file
changes, the engine calls `reload` on the object that's already loaded, so every
node, script and C++ handle that holds it sees the new colors at once without
re-fetching anything. Without `reload`, the policy is `replace`: the engine loads
a fresh object, moves every handle over to it (it sends `event::AssetReplaced`
so systems can rebind), and frees the old one once nothing uses it.

| Policy | When the file changes | Pick it when |
|---|---|---|
| `in_place` | `reload(bytes)` on the live object | The object can be updated safely (plain data like a palette) |
| `replace` | A new object from `load`; handles move to it | Building the object is expensive or holds GPU resources, so you'd rather swap whole objects |

Either way, after the change the engine sends `event::AssetReloaded` with the
uid, the type id and whether it was replaced, so anything derived from the
asset (a texture made from the palette, say) can rebuild.

Hot reload has limits worth knowing before you rely on it:

- It runs only in the editor, and only while the game isn't advancing: edit
  mode, or paused. A running game never has an asset change under it.
- The engine checks file times every `assets.hot_reload.interval` seconds
  (default 1) while `assets.hot_reload.enabled` is on (default true).
- It only watches assets that are loaded. A file nothing has loaded yet is
  simply read fresh the first time something asks for it.

\hood
`reload` runs on the main thread during `Engine::tick`, between frames. Because
the game isn't advancing, no node tick is reading the palette on a worker at that
moment, which is what makes the plain assignment in `reload` safe. If your asset
is also read by a thread of your own (an audio mixer, a render thread), that
thread still needs its own lock. See @ref manual_assets for the whole pipeline.
\endhood

## Step 5: New Palette

@snippet asset_type/src/palettes/palette.cpp create

`create` returns the bytes of a brand new file. Because it exists, the asset
browser's right-click menu gets **Art > Palette** (the submenu is the
`Category`), which asks for a name, writes those bytes to `<name>.cpal`, writes a
`.meta` with a fresh uid, and adds it to the database. Keep the starting content
valid and a little self-explanatory, since it's the first thing a teammate sees.

## Step 6: importing .hex files

Lospec's `.hex` download is one `rrggbb` per line with no `#` and no names. The
importer reads it with the same parser (which accepts a missing `#`), optionally
sorts it, and writes a `.cpal`:

@snippet asset_type/src/palettes/palette.cpp import

The `assets::ImportContext` tells you where things are and collects what you
wrote:

| Member | What it is |
|---|---|
| `source` | Real path of the file being imported, e.g. `C:\...\artwork\palettes\sunset.hex` |
| `source_uri` | Its virtual path, `artwork://palettes/sunset.hex`. We write it into the output as a comment |
| `dest_dir` | The folder outputs go into |
| `staging` | True when the editor imports into a staging folder (a reimport) and decides afterwards what to keep |
| `report(fraction, message)` | Progress for the import window. Worth calling for anything slower than a second |
| `wrote(path, type, uid = 0)` | Records an output. The editor writes a `.meta` for each one; pass a uid to keep one across reimports |

Return `assets::ImportResult::success()`, or `failure("message")` to show the
message in the import window and discard the outputs. Our importer fails on a
file with no colors in it, with "sunset.hex has no colors in it".

The settings struct is how the import window gets its options:

@snippet asset_type/src/palettes/palette.hpp import_settings

A nested struct named exactly `ImportSettings`, marked `[[ToastStruct]]`,
becomes a card of options in the import window: one checkbox here. The editor
sends the values to the engine as JSON keyed by field name, and the generated
code fills the struct before calling `import`. Field attributes shape the card:

| Attribute | Effect |
|---|---|
| `Name("Sort by lightness")` | The label. Without it, the label is the raw field name (`sort_by_lightness`) |
| `Tooltip("...")` | Hover text |
| `Group("Colors")` | Prefixes the label (`Colors: Sort by lightness`) |
| `Enum("A", "B", "C")` | On an integer: a dropdown, the value is the index |

Booleans, integers, floats and strings are supported. The values you picked
are stored in the outputs' `.meta` files, so a reimport uses the same ones.

To try it, download any palette from Lospec as `.hex`, put it in the project's
`artwork/palettes/` folder, then **Import** in the asset browser's toolbar.
Pick the file, tick **Sort by lightness** if you like, and import it into
`assets/palettes/`. Or drag the `.hex` straight from Explorer onto the asset
browser, which opens the compact import window.

@image html tutorial_asset_import_window.svg "The import window with the Palettes extension loaded. (1) sunset.hex ticked. (2) The PALETTE chip: the editor knows .hex because the asset type lists it in Sources. (3) The Palette settings card, built from Palette::ImportSettings, with Sort by lightness turned on. (4) Where the .cpal will go"

Because the output's `.meta` remembers the source and its hash, the editor
notices when you replace the `.hex`: the next time the project opens it asks
"artwork://palettes/sunset.hex changed since it was imported. Reimport it?".

## Step 7: a thumbnail

@snippet asset_type/src/palettes/palette.cpp thumbnail

The editor asks for a thumbnail when it first shows the file and again when the
file changes. `ctx.source` is the file, `ctx.size` the edge length it wants,
and you fill `ctx.rgba` with `size * size` RGBA8 pixels, row by row. Return
`false` to fall back to the type icon. The result is cached in
`.toast/thumbnails/<uid>.png`, so a thumbnail can afford to parse the file; it
isn't called every frame.

Note that the thumbnail reads the file itself rather than going through
`load`. It runs on behalf of the asset browser, for files that may never be
loaded by the game, and loading them would keep them in memory.

## Step 8: Lua methods, and the extension class

Now the extension class, in `palettes_extension.cpp`. Its only job is adding
Lua methods to palette assets:

@snippet asset_type/src/palettes/palettes_extension.cpp palette_of

@snippet asset_type/src/palettes/palettes_extension.cpp init

`toast::lua::assetMethod(type, name, fn)` adds `asset:name(...)` to every Lua
Asset value of that type. Your function gets the raw Lua state and the asset's
handle; the arguments after the asset start at stack slot 2, and you return how
many results you pushed. `paletteOf` turns a wrong type into a Lua error instead
of a bad cast, because a script can hand any asset to any method.

From a script:

```lua
local M = {}

function M:begin()
	local palette = toast.load(palettes.sweetie)    -- core://Palettes/palettes/sweetie.cpal
	print(palette:count() .. " colors")
	self._palette = palette
end

function M:tick()
	-- cycle through the colors, one per second
	local c = self._palette:color(math.floor(Time.uptime()) + 1)
	Debug.drawSolidSphere(self.world_position, 0.5, c)
end

return M
```

`toast.load` returns an Asset and keeps it loaded for as long as the script
holds it. Asset methods aren't in the generated stubs, so for autocomplete,
ship a hand-written stub in the extension's `assets/lua/` folder. The editor
copies every `.lua` file there into the project's `.toast/lua/` when it syncs
definitions:

@include asset_type/assets/lua/palettes.d.lua

## Step 9: shipping a palette with the extension

Anything in an extension's `assets/` folder is mounted at `core://<name>/` while the
extension is loaded, which is how extensions ship default content. The palette above
is `assets/palettes/sweetie.cpal` in the extension, so its URI is
`core://Palettes/palettes/sweetie.cpal`, and `ctx.coreUri("palettes/sweetie.cpal")`
builds that for you. The extension publishes it as `palettes.sweetie` so scripts
don't need to know the path.

Core assets need their `.meta` file committed next to them, like project
assets:

@include asset_type/assets/palettes/sweetie.cpal.meta

The uid is what scenes store when they reference the file, so never change it
after you've shipped.

## Step 10: using palettes from C++ and nodes

In C++, load by URI or uid and get a typed handle:

```cpp
#include <palettes/palette.hpp>

auto palette = assets::load<palettes::Palette>("assets://palettes/sunset.cpal");
if (palette.hasValue()) {
	const glm::vec4 first = palette->swatches().front().color;
}
```

`load` is thread-safe and blocks until the file is read and parsed; the handle
keeps the asset alive. There's no type check (a wrong URI gives you a handle that
casts to the wrong class), so when the URI comes from data, check
`palette->type() == "palette"` first.

On a node, a reflected `assets::Handle<palettes::Palette>` field becomes an
asset slot in the inspector that only accepts palettes, saved in the scene by
uid:

```cpp
[[Reflect]]
assets::Handle<palettes::Palette> palette;
```

For another extension to include `<palettes/palette.hpp>`, it has to list this one
in its `dependencies`. The header is public because the class uses
`PALETTES_API`, so the build copies it into `include/`.

## When you don't need C++ at all

If your data is a set of named fields (enemy stats, a level's settings, loot
tables), you probably don't need an asset type. Write a JSON schema and use
data assets: `.toml` files checked against the schema, with a generated editor
form, hot reload, and typed Lua access. @ref manual_data_schemas covers them.
Write a C++ asset type when the format isn't a set of fields, when something
else produces it (a tool, an import), or when loading has to do real work.

## Going further

- **toast-curves** has a TOML-based asset type (`Loader(toml)`,
  `Reload(in_place)`) with a JSON `Schema(...)` and its own `Editor("curve")`,
  provided by the extension's C# side. Its Lua methods are the same
  `assetMethod` pattern as here, including the type check.
- **mafia-voxels** imports meshes and textures from model files with
  `import`, writes several outputs per source through `ctx.wrote`, and keeps GPU
  resources per asset, which is why some of its types use `replace` reloading.
- **mafia-physics** subclasses the engine's `assets::Data` for its destruction
  material (`Loader(schema_toml)`), so it gets the schema editor for free and
  only adds typed accessors on top.

The API reference for all of it is `assets::AssetTypeInfo`, which is what the
generated code fills in. You can register a type by hand with it when the
attribute isn't enough, for instance for a type whose class lives in a library
you don't control.

Next: @ref tutorial_node_type, a node type of your own.

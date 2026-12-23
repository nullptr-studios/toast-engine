@page manual_assets Assets

@tableofcontents

An asset is a file the engine knows by a stable id. A level, a Lua script, a tuning table, a texture a renderer
extension imported: each one is a file on disk plus a `.meta` file next to it, and the `.meta` is what turns a file into
an asset. Code never asks for "the file at this path". It asks for the asset with this UID, and the asset system
finds the file and the loader for its type, then hands back a handle to the cached result.

Here's every piece a load touches, from the string you pass in to the object you get back. The rest of the page
takes them one at a time.

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  uri [label="\"assets://tuning/player.toml\"", shape=plaintext];
  manifest [label="manifest\nURI -> UID -> {path, type}\n(assets.db or game.db,\nplus core:// .meta scan)"];
  cache [label="cache\nUID -> Asset", shape=cylinder];
  scheme [label="URI scheme table\nassets:// -> <project>/assets"];
  pak [label="mounted .pak\n(shipped game)"];
  disk [label="file on disk\n(editor)"];
  registry [label="type registry\n\"data\" -> AssetTypeInfo"];
  loader [label="loader\nraw / toml / schema_toml"];
  handle [label="Handle<Data>\n(ref counted)", shape=ellipse];
  uri -> manifest [label="resolveURI"];
  manifest -> cache [label="hit?"];
  cache -> handle [label="yes"];
  manifest -> scheme [label="miss"];
  scheme -> pak [label="scheme mounted"];
  scheme -> disk [label="otherwise"];
  pak -> loader [label="bytes"];
  disk -> loader [label="bytes"];
  registry -> loader [label="picks"];
  loader -> cache [label="new Asset"];
}
@enddot

## The .meta sidecar

Every asset has one. The editor writes it when a file enters the asset browser, and moves
it along when you rename or move the asset. Here's a real one, from a weapon table in our game:

```toml
uid = "ZkyT_JXuQfI"
type = "data"
created_at = "2026-11-13T13:24:00.0000000Z"
modified_at = "2026-11-19T22:04:37.4469824Z"
```

The two keys the engine cares about are `uid` and `type`. The UID is a 64-bit value written as 11 characters of
URL-safe base64, and it never changes. Rename the file or move it to another folder and everything that points at it
still finds it. The type is an asset type id like `data`, `script` or `node`, and it decides which
loader runs. The editor adds more keys for itself (`source` and `import_settings` for imported art, `tags` for the
asset browser), and the engine ignores them.

Don't hand-copy an asset together with its `.meta` into another folder of the same project. You now have two files
with the same UID and whichever the database sees last wins. The asset browser's copy and paste gives the copy a fresh
UID for exactly this reason.

## Where assets live: URIs

Paths inside the engine are virtual, written `scheme://path`. Each scheme maps to a folder:

| Scheme | Folder | Holds |
|---|---|---|
| `assets://` | `<project>/assets` | Your content. One scheme per entry in `project.databases`. |
| `project://` | the project root | Anything at the top level. |
| `config://` | `<project>/config` | Project settings, one TOML per group (see @ref manual_settings). |
| `artwork://` | `<project>/artwork` | Source art the importers read: `.png`, `.fbx`, ... |
| `cache://` | `<project>/.toast/cache` | Editor cache, including the asset database. |
| `saved://` | the save folder | Per-user saves and settings. |
| `core://` | engine and extension content | See below. |

`assets` is only the default. `project.databases` is a list, and each name in it becomes a scheme backed by a folder
of the same name under the project root. Our game has three:

```toml
# config/project.toml
databases = [ 'assets', 'demos', 'office' ]
```

so `demos://intro/street.tnode` is a real path there. Changing the list needs a restart.

### core:// and extension content

Every extension that ships an `assets` folder gets it mounted at `core://<extension name>/`, using the `name` from
its `.toast` manifest. The mount happens while the extension loads, before its `init()` runs, so an extension can
load its own content from `init()`. Extension assets aren't in the project database; the engine finds them by
scanning their folders for `.meta` files every time it rebuilds the manifest.

Extension names are display names, so they have spaces: the voxel renderer's demo scene is
`core://Mafia Voxels/demo/voxel_demo.tnode`. URIs are matched exactly, case and slashes included, so get the name
right. Where you type a URI as text (the console, a settings file) quote it when it has a space.

@hood
`toast::uri::resolve()` turns a URI into a real path. `core://name/rest` goes to the folder mounted as `name` if there
is one, and to the `core` scheme's own root otherwise. The extension's mount belongs to its module and is removed at
unload step 400, after its assets and types are gone. `toast::uri::fromPath()` goes the other way, on every platform:
it picks the scheme or mount whose folder contains the path most closely, so a file in an extension's assets comes
back as `core://<name>/...` rather than `project://...`. @ref manual_uri covers schemes and mounts in full.
@endhood

## The manifest

The engine doesn't walk the `assets` folder looking for files. It reads a manifest: a table of UID, type, database
and path for every asset in the project. In the editor that's the SQLite database `cache://assets.db`, which the
editor keeps in sync with the `.meta` files and rebuilds when you add, move or delete assets. The engine opens it
read-only, so both can have it open at once. A shipped game reads `game.db` instead, written by the build step.

When the editor rebuilds the database it sends `event::ReloadAssetsManifest`, and the engine re-reads it. An asset
you created outside the editor (with a script, say) isn't loadable until that happens; the load fails with
`Asset with UID ... not found in manifest` or `Could not resolve URI to UID: ...`.

A few details of the rebuild matter when something goes missing:

- The engine reads four columns, `uid, type, db, path`, from the `assets` table and builds each URI as
  `<db>://<path>`.
- Rows whose `db` is `core` are dropped if the file isn't on disk and no `core.pak` is mounted, so a stale row can't
  point at an extension you've since removed.
- After the database, every extension's `core://` folder is scanned for `.meta` files. Those entries win over a
  database row with the same UID. A `.meta` without a `uid` key is skipped quietly; one that isn't valid TOML logs
  `Could not read <path>: <error>` and is skipped.
- Before any of that, the rebuild frees every cached asset nothing holds. Assets that are still held stay cached
  even if their row is gone, and keep working until they're freed.
- The database is opened read-only with a two second busy timeout, so the editor can be writing to it at the same
  time. If it can't be opened you get `Could not open asset database <file>: <sqlite error>` and an empty manifest.

The log tells you how it went. A healthy rebuild prints `Manifest reloaded from <file>: <n> assets tracked`, then
`<n> assets of the extensions indexed` if any extension ships content. If you see
`Asset database not found` or `No asset database configured, manifest is empty` instead, nothing will load: in
the editor that means the asset browser hasn't built `assets.db` yet, and in a player it means `game.db` wasn't
opened.

The lookups that only read the manifest are cheap and load nothing:

| Function | Returns |
|---|---|
| `assets::resolveURI(uri)` | The UID for a path, or `nullopt`. |
| `assets::uriOf(uid)` | The path for a UID, or an empty string. |
| `assets::typeOf(uid)` | The type id, or an empty string. |
| `assets::listByType("node")` | Every UID of one type. |
| `assets::findByName("hero.tnode")` | Every UID whose file has that name, in any folder. |

## Loading an asset

```cpp
#include <toast/assets/assets.hpp>
#include <toast/assets/data.hpp>

auto tuning = assets::load<assets::Data>("assets://tuning/player.toml");
if (!tuning.hasValue()) {
	return;    // the log says why
}
const f32 speed = (*tuning)["speed"].as<f32>();
```

`assets::load()` takes a URI or a UID. The first call reads the file and runs the type's loader; the result is cached.
Every later call, from anywhere, returns the same object until it's freed. A failed load returns an empty handle and
logs the reason; it never throws. UID 0 gives an empty handle without logging, so an unset field costs nothing.

The `<T>` is a cast, not a check. Ask for a `Data` and get a script, and you'll be reading a `Script` through a
`Data` pointer. When the UID comes from user data, check `assets::typeOf()` first.

Loading is thread-safe, and slow on purpose in one specific way: the asset manager holds one mutex for the whole
load, file read and parse included. Two threads asking for the same asset never build it twice, but a big file
blocks every other load until it's done. Load what you need up front rather than in a hot loop on a worker.

`assets::isReady()` tells you whether the asset manager exists. It's created in `Engine::init()`, after the settings
and before extensions, so don't load from a static initializer.

### Every way a load can fail

A failed load always comes back as an empty handle, and the log line says which step gave up. This is the whole
path, in order:

@htmlonly<pre class="mermaid">
flowchart TD
  A["assets::load(uri)"] --> R{{"URI in manifest?"}}
  R -->|no| E1["Could not resolve URI to UID"]
  R -->|yes| B["assets::load(uid)"]
  B --> Z{{"uid == 0?"}}
  Z -->|yes| N["empty handle, no log"]
  Z -->|no| L["lock the manager"]
  L --> C{{"in the cache?"}}
  C -->|yes| H["handle to the cached object"]
  C -->|no| M{{"UID in manifest?"}}
  M -->|no| E2["Asset with UID ... not found in manifest"]
  M -->|yes| P{{"scheme known?"}}
  P -->|no| E3["Could not resolve virtual path"]
  P -->|yes| F{{"bytes readable?"}}
  F -->|no| E4["Could not open file / Pack mount ... does not contain"]
  F -->|yes| T{{"type registered?"}}
  T -->|no| E5["No loaded module provides asset type"]
  T -->|yes| X{{"loader ok?"}}
  X -->|threw| E6["Failed to parse TOML asset / Failed to load asset"]
  X -->|returned null| E7["Failed to create asset of type"]
  X -->|yes| S["store in cache"] --> H
</pre>@endhtmlonly

| Log line | What it means | What to do |
|---|---|---|
| `Could not resolve URI to UID: <uri>` | No manifest entry has exactly that path. | Check spelling, case and the scheme. If you just created the file, let the asset browser pick it up first. |
| `Asset with UID <uid> not found in manifest` | The UID came from a prefab or a field, and no `.meta` claims it any more. | The asset was deleted, or its `.meta` was regenerated with a new UID. Repoint the field. |
| `Could not resolve virtual path: <uri>` | The manifest row names a scheme nobody registered, usually a database you removed from `project.databases`. | Put the database back or move the asset. |
| `Could not open file: <path>` | The manifest says the file exists, the disk disagrees. | The file was moved outside the editor. Let the editor rebuild the database. |
| `Pack mount '<scheme>://' does not contain '<path>'` | Shipped game only: the pak was built without that file. | Rebuild the game. |
| `No loaded module provides asset type '<type>' (asset <uri>)` | The extension that registers the type isn't loaded, or failed to load. | Enable the extension, or check the log above for its load error. |
| `Failed to parse TOML asset <uri>: <error>` | A `toml` or `schema_toml` file has a syntax error. | Fix the file. |
| `Failed to load asset <uri>: <error>` | The type's loader threw. The message is the exception's. | Depends on the type. |
| `Failed to create asset of type '<type>' for <uri>` | The loader returned null, or the type has no loader function for its `Loader` kind. | Usually an extension bug: `Loader(toml)` on a class whose `load` takes bytes, say. |

None of these throw and none of them are cached. The next `load()` of the same UID tries again from the top, which
is what you want after fixing the file, and what you don't want in a loop that runs every frame: a missing asset
logs one error per call.

### How bytes become an object

Each type picks one of three loaders. The difference is how much parsing the asset manager does before your code
sees the file:

| Loader | You get | Pick it when |
|---|---|---|
| `raw` (default) | The file's bytes as `std::vector<u8>`. | Binary formats, or text you parse yourself. |
| `toml` | A parsed `toml::table`. | Plain TOML with no schema. |
| `schema_toml` | The parsed table plus a `Handle<Schema>`. | TOML that names a schema with a root `schema = "<uid>"` key, like `data` files. |

For `schema_toml` the manager reads the `schema` key itself. It has to be exactly 11 characters (a UID string); the
schema is taken from the cache or parsed on the spot. If the key is missing, the wrong length, names a UID the
manifest doesn't have (`Schema UID <uid> not found in manifest (asset <uri>)`), or the schema doesn't parse
(`Could not parse schema for asset <uri>: <error>`), your loader still runs, with an empty schema handle. That's on
purpose: a data file whose schema broke still opens, it just loses its validation and defaults.

Prefabs skip all of this. A `node` asset is parsed as text when the engine runs in editor load mode and as binary
in game mode, and the type registry is never consulted.

## Handles

@ref assets::Handle "assets::Handle<T>" is a reference-counted pointer to a loaded asset, plus the asset's UID and URI. Copying it adds a
reference and moving doesn't. The count tells the manager whether anyone still uses the asset.

A handle can be empty and still carry a UID. That happens when a prefab points at a file that failed to load: the
node keeps the UID, so saving the prefab doesn't lose the reference. Compare handles with `==` and you compare UIDs,
not pointers. `hasValue()` is the "did it load" check.

Put handles on your nodes as reflected fields and the engine does the rest:

```cpp
class [[ToastNode]] GAME_API Door : public toast::Node3D {
	[[Reflect]] assets::Handle<assets::Data> m_tuning;
	[[Reflect]] std::vector<assets::Handle<assets::Script>> m_extra_scripts;
};
```

Prefabs save the UID and the inspector shows an asset picker filtered to the type. Assigning a new UID (from the
inspector, Lua or a prefab) loads the asset. See @ref manual_reflection for what the generator does with these fields.

@image html manual_assets_picker.svg "The asset picker for a data slot, opened by clicking the field. A reflected Handle of Data gets the same picker; this one is a script slot on the Grunt node. (1) The empty slot, shown as (data). (2) Search narrows the list by name. (3) The slot asks for EnemyStats, so only data assets that use that schema are offered: grunt, and not the weapons in the same project. (4) Select assigns the asset and loads it"

This is everything a handle does:

| Member | What it does |
|---|---|
| `hasValue()` | True if it points at a loaded asset. False for empty handles and for unresolved UIDs. |
| `uid()` | The UID. Can be non-zero when `hasValue()` is false. |
| `path()` | The URI the handle was made with. Empty for handles built from a bare pointer. |
| `get()`, `*`, `->` | The asset, typed as `T`. `->` gives null on an empty handle; `get()` and `*` are undefined. |
| `as<U>()` | A new handle to the same asset typed as `U`. No check, and it adds a reference. |
| `==`, `<` | Compare UIDs, so handles work as map keys. |
| `onChangeCallback(fn)` | See below. |

Copying a handle is cheap but not free: it's an atomic increment and a string copy (the URI). Two threads may copy
handles to the same asset at once. Don't copy one handle from one thread while another thread assigns to it; the
count is atomic but the handle itself isn't.

### Change callbacks

A handle can tell you when it's reassigned:

```cpp
m_tuning.onChangeCallback([this] { readTuning(); });
```

The callback runs on every copy, move or assignment *into* that handle, synchronously, on whatever thread did the
assigning. That includes the inspector picking a different asset and hot reload rebinding the handle to a replaced
object. Callbacks aren't copied with the handle and can't be removed.

You can add a callback from inside another callback, or from another thread while one runs. The new one goes into a
pending list and joins at the start of the next dispatch, so it first runs on the *next* assignment, never in the
middle of the current one.

## Assets from Lua

Scripts see assets as one userdata type, `Asset`. You get one from `toast.load(uri)`, from a node's asset field,
or from an asset script var. The proxy holds a handle, so the asset stays loaded for as long as Lua keeps the value
around (until the garbage collector gets to it, which is later than you'd think).

```lua
local tuning = toast.load("assets://tuning/player.toml")
if tuning:hasValue() then
    print(tuning:type(), tuning.speed)    -- "data", then a field straight from the file
end
```

| On an `Asset` | Gives you |
|---|---|
| `a:path()` | The URI, as a string. |
| `a:uid()` | The UID as an integer. |
| `a:hasValue()` | Whether it loaded. |
| `a:type()` | The type id, or `""` if it didn't load. |
| `a:get("field")` | A top-level field of a `data` asset, or nil. |
| `a.field` | Same as `get`, for any key that isn't one of the five names above. |
| `tostring(a)` | `Asset(<uri> #<uid>)`, handy in prints. |

Keys are looked up in that order: the built-in methods first, then methods an extension added for this asset type, then
data fields. A data field called `path` is therefore only reachable through `a:get("path")`. Data values come over
converted: numbers, strings, booleans, `vec2`/`vec3`, colors, nested tables, assets as more `Asset` values, and
node references resolved against the node running the script (nil if they don't resolve).

Assets are read-only from Lua. `tuning.speed = 3` raises
`Asset 'assets://tuning/player.toml' (data) is read-only; field 'speed' cannot be assigned from Lua`.

A missing asset doesn't raise. `toast.load` logs the same `Could not resolve URI to UID` as C++ and returns an
`Asset` whose `hasValue()` is false, so check it.

Extensions add methods per type with `toast::lua::assetMethod()`. The curves extension does this so a script can call
`curve:eval(0.5)`:

```cpp
lua::assetMethod("curve", "dimension", [](lua_State* l, const assets::HandleBase& handle) -> i32 {
	lua::Convert<i32>::push(l, static_cast<i32>(curveOf(handle).dimension()));
	return 1;
});
```

Every registered type with a Lua name also gets a global marker (`Data`, `Script`, `Schema`, plus whatever extensions
register, such as `Note`). Script vars use them to say which asset type a slot takes; @ref scripting_vars covers
that, and @ref scripting_nodes_assets covers asset fields on nodes.

## Reading and writing files directly

Sometimes you want a file's bytes and not an asset: a shader compiler probing for a cached module, a tool dumping a
report. These go through the same URI schemes and the same pak mounts, but skip the manifest and the cache.

| Function | What it does | Logs on a miss |
|---|---|---|
| `assets::tryLoadBytes(uri)` | Reads a file, pak first, then disk. `nullopt` if it isn't there or the URI has no `scheme://`. | No. |
| `assets::saveBytes(uri, bytes)` | Writes a file, creating folders. Doesn't touch the manifest or the cache. | Yes. |
| `assets::save(uid)` | Writes a *loaded* asset back over its file, in editor format. | Yes. |
| `assets::replacePrefab(uid, prefab)` | Puts a prefab into the cache under a UID without reading any file. | No. |

`assets::save()` only works for assets that implement `assets::ISaveable` (prefabs and data do). Calling it on
anything else is an assert, not an error: it's a programming mistake. On success it logs
`Saved asset: <uri> (<type>)`.

`saveBytes` over a file that belongs to a loaded asset doesn't update that asset straight away. Hot reload notices the
new timestamp at its next check and reloads it like any other edit, so you see the change about a second later in
the editor, and never in a shipped game.

`replacePrefab` is what the editor calls right after saving a scene, so the engine doesn't parse the file it was
just handed. It also drops any hot reload that was pending for that file and records the new timestamp, which
stops the save from coming back as a reload a second later.

## Asset types

Every type is one `assets::AssetTypeInfo` in a process-wide registry: its id, its file extensions, which loader
reads it, what hot reload does with it, plus optional hooks the editor uses. The engine
registers three itself:

| Type id | Files | Class | Loader | Hot reload |
|---|---|---|---|---|
| `schema` | `.schema.json` | `assets::Schema` | raw bytes | replace |
| `script` | `.lua` | `assets::Script` | raw bytes | in place |
| `data` | `.toml` | `assets::Data` | TOML plus its schema | in place |

Prefabs (`node`, `.tnode`) aren't in the registry at all. The asset manager special-cases them: text in the editor,
binary in a shipped game. @ref manual_nodes covers what's in them, and @ref manual_data_schemas covers `schema` and
`data`.

Extensions add their own types: the voxel renderer has meshes and textures, the physics extension has physics
materials, the input extension has actions. You almost never fill an `AssetTypeInfo` by hand. Tag the class and the
reflection generator writes the registration, which runs when your extension loads. This is the `Note` type from
the dummy game in `tools/dummy_game`:

```cpp
class [[ToastAsset(Extension(".tnote"), Name("Note"), Icon("sticky-note"), Category("Dummy"))]] DUMMY_API Note
    : public assets::Asset {
public:
	struct [[ToastStruct]] ImportSettings {
		bool uppercase = false;
	};

	explicit Note(std::string text) : m_text(std::move(text)) { }

	auto type() const -> std::string_view override { return "note"; }

	static auto load(std::vector<u8> bytes) -> std::unique_ptr<Note>;
	void reload(std::vector<u8> bytes);
	static auto create() -> std::vector<u8>;
	static auto import(assets::ImportContext& ctx, const ImportSettings& settings) -> assets::ImportResult;

private:
	std::string m_text;
};
```

The generator finds the hooks by name. `load` is required; it matches the loader you picked with `Loader(raw)`
(the default), `Loader(toml)` or `Loader(schema_toml)`. Having `reload` makes hot reload rewrite the object in place,
having `create` puts the type under Create in the asset browser, and having `import` with an `ImportSettings` struct
makes it an importer for artwork files. The type id defaults to the class name in snake_case; `type()` must return the
same string, because the manager uses it to find the reload function and to know which module owns the asset.

@ref tutorial_asset_type builds a type end to end, editor side included. The @ref assets::AssetTypeInfo docs show the
registration written by hand, for the rare case the attribute can't express.

There's a fifth hook, `thumbnail(assets::ThumbnailContext&)`, which draws the picture the asset browser shows on the
tile. The editor asks for a square of `size` pixels (256 by default) as RGBA8; anything you write past
`size * size * 4` bytes is thrown away, and returning false falls back to the type's icon. The full list of
attribute options (`Type`, `Name`, `Icon`, `Color`, `Chip`, `Sources`, `Outputs`, `Editor`, `Schema`, `ReadOnly`...)
is in the table on @ref tutorial_asset_type and in @ref tools_reflection.

Once the engine is running, the editor writes `.toast/lua/asset_types.d.lua` with one `---@class <LuaName> : Asset`
per registered type, so the Lua language server knows about your type too. A type registered with an empty Lua name
stays out of Lua entirely.

@note Registering a type id another module already registered logs a warning and the last one wins. Use ids that
won't collide, like `voxel_material` rather than `material`.

@hood
`assets::findType()` returns a pointer into the registry. It stays valid until the module that registered the type
unloads or someone re-registers the id, so look it up when you need it and don't keep it across frames.
`assets::forEachType()` walks a copy of the registry in type id order, which means the visitor can call
`registerType()` without deadlocking. If you write an `AssetTypeInfo` by hand, call `assets::setHandleType<T>()`
before `registerType()`; without it the type still loads, but the console and reflection can't build a typed
`Handle<T>` from a type name.
@endhood

## Hot reload

Save a file in your text editor or the asset browser and the running engine picks it up. Every
`assets.hot_reload.interval` seconds (1 by default) the engine checks the timestamp of each *loaded* asset whose type
can be reloaded, and reloads the ones that changed. What reload means depends on the type:

| Policy | What happens | Who notices |
|---|---|---|
| in place | The type's `reload` rewrites the existing object. Every handle keeps pointing at it. | `event::AssetReloaded` |
| replace | A new object is loaded and swapped into the cache. The old one stays alive until its handles let go. | `event::AssetReplaced`, then `event::AssetReloaded` |
| none | Nothing. The change shows up next time the asset is freed and loaded again. | |

On `AssetReplaced`, node owners rebind every reflected handle that pointed at the old object, so node fields follow
the new one by themselves. Handles you keep anywhere else (a service, a cache in your extension) still point at the old
object; listen to the event and reload them if that matters.

Scripts and prefabs have their own paths. A changed `.lua` gets its bytes swapped and `event::ScriptAssetReloaded`
makes every node running it rebuild its script runtime. A changed `.tnode` is parsed fresh and
`event::PrefabAssetReloaded` makes worlds rebuild the instances of that prefab.

A reload that fails (a parse error, a half-written file) logs and keeps the old object, so a typo never takes the
scene down. Data files get one extra check: if the file no longer names the schema it was loaded with, the reload is
skipped with a warning, because that's usually a save caught halfway.

Here's one reload from start to finish. Everything runs on the main thread, in the asset step at the end of
`Engine::tick()`:

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant Tick as Engine::tick (main thread)
  participant AM as AssetManager
  participant Disk
  participant Bus as event bus
  participant Owners as node owners / worlds
  Tick->>AM: pollModifiedAssets() every hot_reload.interval
  AM->>Disk: stat each loaded, reloadable asset
  Disk-->>AM: timestamps
  Note over AM: different from last time? queue it
  Tick->>AM: applyPendingReloads()
  AM->>Disk: read the queued files (lock held)
  Note over AM: in place: reload() on the live object<br/>replace: new object, old one retired<br/>node: parse a fresh Prefab copy
  AM-->>Bus: AssetReplaced (replace only)
  Bus-->>Owners: rebindAssetHandles(uid)
  AM-->>Bus: AssetReloaded / ScriptAssetReloaded
  AM-->>Tick: list of reloaded assets
  Tick-->>Bus: PrefabAssetReloaded for each .tnode
  Bus-->>Owners: rebuild that prefab's instances
</pre>@endhtmlonly

The events go out after the manager lets go of its lock, so a listener can call `assets::load()` without
deadlocking. They're sent with `event::send`, which means they're queued and reach subscribers at the next event
dispatch, not inside the reload.

There are limits, and they're deliberate:

- Hot reload only runs in the editor's load mode, never in a shipped game.
- It waits while a game is running in the editor. Assets don't change under a running simulation; stop the game and
  they catch up. A *paused* game doesn't count as running, so pausing is enough to let a reload through.
- The first check after a load only records the timestamp. A file edited between its load and that first check isn't
  noticed until it changes again.
- Any change of timestamp counts, older included. Reverting a file in git reloads it.
- Only loaded assets are checked. Editing a file nobody has loaded costs nothing, and the next load reads the new
  contents anyway.
- Each check is one `stat` per loaded, reloadable asset, taken with the manager's lock held. With thousands of assets
  loaded you'll see it in Tracy as the `Assets` zone; raise `assets.hot_reload.interval` if it bothers you.

A failed reload doesn't retry. The asset keeps its old contents until the file's timestamp moves again, so fix the
file and save it once more.

The editor also uses the in-place path for live previews: while you edit an asset with unsaved changes it sends
`event::PreviewAsset` with the new contents, the engine runs the type's `reload` on them without touching the file,
and sends `AssetReloaded`. Types without an in-place reload just don't preview.

## When assets are freed

Reaching zero references doesn't free an asset. Every `assets.unload.interval` seconds (30 by default) the engine
sweeps the cache and frees whatever nobody holds. Set it to 0 to keep everything loaded. Sending
`event::ClearUnusedAssets` sweeps right away, and so does a manifest reload.

The sweep runs on raw time, so it keeps going while the game is paused.

Put together, a cached asset goes through these states:

@htmlonly<pre class="mermaid">
stateDiagram-v2
  direction LR
  [*] --> Held: first load()
  Held --> Unused: last handle dropped
  Unused --> Held: load() or copy again
  Unused --> [*]: sweep (timer, ClearUnusedAssets,<br/>manifest reload)
  Held --> Retired: hot reload, replace mode
  Retired --> [*]: its last handle dropped, next sweep
  Held --> [*]: owning module unloads (evicted, handles dangle)
</pre>@endhtmlonly

"Retired" is the old object after a replace reload. It's out of the cache, so `load()` returns the new one, but it
stays alive for whoever still holds a handle to it, and the sweep frees it once nobody does.

Because freeing is lazy, a `load()` straight after dropping the last handle is a cache hit. That's handy for scene
changes: the next level reuses whatever the last one had loaded, as long as the switch happens inside one sweep
interval. If you need to free memory right now (before a big streaming load, say), send `event::ClearUnusedAssets`.
The sweep logs `Cleared <n> unused assets from cache` when it frees anything.

### Unloading with extensions

When an extension unloads (you turned it off, or it's being hot reloaded after a rebuild), its assets have to go
before its code does: their vtables and loader functions live in its library. The unload runs in a fixed order:

1. The World is saved and destroyed before any extension unloads.
2. Each module's own node owners go at unload step 1.
3. Its loaded assets are freed at step 300, referenced or not.
4. Its asset types leave the registry at step 310.
5. Its `core://` mount goes at step 400.

Nodes are gone by step 300, so the handles that can still point at a freed asset are the ones held outside nodes: a
service, a static, another extension's cache. Those dangle. The engine logs each one
(`<uri> (<type>) is still referenced while its module unloads`) and then an error with the count. If you see it, find
who holds the handle and drop it in your extension's `unload()`.

@hood
`Asset` has an intrusive atomic reference count, bumped with relaxed ordering; it's a hint for the sweeper, not a
lifetime guarantee across threads. At shutdown the manager frees unreferenced assets in passes until nothing changes
(a freed `Data` can drop the last reference to its `Schema`), then leaks what's still referenced on purpose and sets a
flag that makes later handle destructors skip their release. Nodes destroyed after the manager don't touch freed
memory.

`assets::resolveURI()` and `assets::uriOf()` read the manifest maps without the manager's lock. Don't call them while
another thread might be reloading the manifest. The same goes for `assets::load(uri)`: it resolves the URI through
that unlocked path before taking the lock for the load, so loading by UID is the safer choice on a worker thread.
`resolveURI()` also assumes the manager exists (`uriOf()` checks, `resolveURI()` doesn't), so test
`assets::isReady()` first in code that might run before `Engine::init()`. `AssetManager::search()` loads every asset whose path contains the
query, so a short query can pull half the project into memory; it's there for tools.
@endhood

## Shipped games

A built game has no `assets.db` and usually no loose files. The editor's build step packs each database folder into
a `.pak` (`assets.pak`, `core.pak`, ...) with the packer (baking every prefab to binary on the way) and writes `game.db`
listing the assets and the paks. The player opens `game.db`, mounts each pak under its scheme, and from then on every
read for that scheme comes out of the pak. Your code doesn't change: `assets::load("assets://levels/intro.tnode")`
works the same.

Only prefabs are converted. Data stays TOML and scripts stay Lua; extension types ship as whatever bytes their files
hold.

What the player does with `game.db`, in order:

1. It switches the asset manager to game load mode (`toast_set_load_mode(1)`), before the engine is initialized.
   From then on `.tnode` files are read as binary and `cache://assets.db` is never looked at.
2. It opens `game.db`. The file must have an `assets` table, or you get `<file> is not an asset database (no 'assets'
   table)`.
3. If there's also a `paks` table, every row's `file` (relative to `game.db`'s folder) is mounted under its `db`
   scheme. A missing pak logs `Pak '<file>' for '<scheme>://' is missing: <path>` and the database isn't adopted.
   Paks that did mount stay mounted. A database without a `paks` table reads loose files instead, which is how you
   test a build without packing.
4. The extension manager reads the `extensions` table to know which extensions the build shipped with.

Mounts are for the life of the process. A scheme can only be mounted once, and a mounted scheme never falls back to
the disk: a file the pak lacks is an error, even if it's sitting right there in the folder.

@hood
Each `PackArchive::read()` reopens the pak, seeks and LZ4-decompresses the entry, so reads from several threads
don't share a stream. Paths are normalized to forward slashes and looked up by an FNV-1a 64 hash, then checked
against the stored path; a hash collision logs a warning and counts as a miss.
@endhood

The pack format and its tools are on @ref tools_packer; the binary prefab format and how the pieces fit are on
@ref arch_assets.

## Settings

The `assets` group (see @ref manual_settings):

| Key | Default | Range | What it does |
|---|---|---|---|
| `assets.hot_reload.enabled` | true | | Check loaded assets for changes on disk. |
| `assets.hot_reload.interval` | 1.0 s | 0.1 to 60 | How often the timestamps are checked. |
| `assets.unload.interval` | 30.0 s | 0 to 3600 | How often unreferenced assets are freed. 0 never frees them. |
| `assets.import.skinned_bounds_padding` | 1.5 | 1 to 4 | Read by mesh importers in extensions, not by the engine. |
| `assets.materials.max_parent_depth` | 16 | 1 to 64 | Read by material types in extensions. Advanced. |

Next: @ref manual_data_schemas

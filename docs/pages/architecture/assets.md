@page arch_assets The asset pipeline and binary formats

@tableofcontents

An asset in Toast Engine is a file with a UID. The editor gives every file a `.meta` sidecar holding that UID, keeps an index
of all of them in a SQLite database, and the engine reads the index to learn where each UID lives. Loading by UID or
by URI goes through one cache, and handles keep cached assets alive by reference count. A shipped game uses the same
code path with the files packed into `.pak` archives and the index in `game.db`.

@ref manual_assets is the user's view. This page follows a file from disk to a `Handle<T>`, through hot reload and
into a packaged game, and documents every format on the way. The engine side is in `engine/src/toast/assets/`; the
editor side is in `toast-editor/app/Assets/`.

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  file [label="assets/rock.ttex"];
  meta [label="assets/rock.ttex.meta\nuid, type, source, tags,\nimport settings"];
  db [label=".toast/cache/assets.db\n(AssetStore, SQLite)"];
  manifest [label="AssetManager manifest\nuid -> {type, db, path}"];
  cache [label="cache\nuid -> unique_ptr<Asset>"];
  handle [label="Handle<Texture>\n(ref count)"];
  registry [label="asset type registry\ntype -> AssetTypeInfo"];
  meta -> db [label="AssetStore.Sync()\n(editor, C#)"];
  db -> manifest [label="reloadManifest()\n(engine)"];
  manifest -> cache [label="load(uid)"];
  file -> cache [label="bytes", style=dashed];
  registry -> cache [label="how to parse", style=dashed];
  cache -> handle;
}
@enddot

## Asset types

The engine doesn't know what a texture is. Every asset type, the engine's own included, is an `assets::AssetTypeInfo`
in a registry (`asset_registry.cpp`), keyed by its type id and tagged with the module that registered it. Most are
written for you by the reflection generator from a `[[ToastAsset(...)]]` class (see @ref arch_reflection), but the
struct is public and you can fill one by hand.

| Field | What it's for |
|---|---|
| `type` | The id stored in `.meta` files and the database, e.g. `"note"`. Must match what the class's `type()` returns |
| `cpp_type` | Fully qualified C++ class, used by the editor to map reflected fields |
| `lua_name` | Global name of the Lua type marker. Empty keeps the type out of Lua |
| `extensions` | File extensions the editor treats as this type |
| `loader` | Which `load_*` function the manager calls (table below) |
| `reload` | What hot reload does: `none`, `in_place` or `replace` |
| `load_raw` / `load_toml` / `load_schema_toml` | Builds the object; only the one matching `loader` is used |
| `reload_in_place` | Rewrites a live object from new bytes; needed for `Reload::in_place` and the editor's live preview |
| `create` | Bytes of a new empty file; when set, the asset browser offers the type under Create |
| `import` | Turns an artwork file into asset files; when set, the import window offers it |
| `thumbnail` | Renders an asset browser thumbnail |
| `handle_type` and its partner | Set by `setHandleType<T>()` so reflection recognizes `Handle<T>` fields |

Registering the same id from a second module logs "Asset type '...' is registered by two modules (... and ...), the
last one wins". `findType()` returns a raw pointer that stays valid until the owning module unloads.

The engine registers three types itself, in `registerCoreAssetTypes()` from the `Engine` constructor:

| Type | Extension | Loader | Reload | Create template |
|---|---|---|---|---|
| `schema` | `.schema.json` | `raw` | `replace` | none |
| `script` | `.lua` | `raw` | `in_place` | a `---@class NewScript` table with `init` and `tick` |
| `data` | `.toml` | `schema_toml` | `in_place` | `schema = ""` |

Prefabs (`node`, `.tnode`) are the odd one out. They aren't in the registry at all; `AssetManager` special-cases them,
because they're text in the editor and binary in a shipped game.

## The manifest

The editor owns the index. `AssetStore.Sync()` walks every content database, re-parses only the `.meta` files whose
mtime changed, upserts rows into `.toast/cache/assets.db` in one transaction, and deletes rows whose meta is gone. When
it's done the app sends `ReloadAssetsManifest`, and `AssetManager::reloadManifest()` reads

```sql
SELECT uid, type, db, path FROM assets
```

into an in-memory map from UID to type and virtual path. The database is opened read-only with WAL and a 2 s busy
timeout, so the editor can keep writing while the engine reads.

Extensions' own assets aren't in that database. After reading the rows, `indexCoreMounts()` scans every
`core://<extension>/` mount for `.meta` sidecars and adds those. Core rows whose file is missing (and that no core pak
provides) are dropped.

A packed game has no editor, so its manifest comes from the `game.db` passed to `toast_open_asset_database()`. Opening
it also mounts every pak listed in its `paks` table, with paths relative to the database's folder.

### URIs

A URI is `<scheme>://<path>`. These schemes always exist:

| Scheme | Points at (source project) |
|---|---|
| `project://` | The project root |
| `config://` | `config/`, the project layer of the settings |
| `artwork://` | `artwork/`, source files that get imported |
| `cache://` | `.toast/cache` (`cache/` in a packed game) |
| `saved://` | The per-user save folder |
| `core://` | The SDK's `assets/`, plus `core://<extension name>/` for each loaded extension's `assets/` |
| `<db>://` | One per content database in the project file, usually just `assets://` |

@ref manual_uri covers schemes and mounts from the user's side. `resolveURI()` maps a URI to a UID through the manifest. `uri::fromPath()` goes the other way for real files: the
longest root that contains the path wins, mounts included.

## Loading

`assets::load(uid)` and `assets::load<T>(uri)` both end in `AssetManager::load(UID)`.

\htmlonly<pre class="mermaid">
flowchart TD
  A["load(uid)"] --> Z{{"uid == 0?"}}
  Z -->|yes| N["empty handle"]
  Z -->|no| L["lock the manager's mutex"]
  L --> C{{"in the cache?"}}
  C -->|yes| R["return it"]
  C -->|no| M{{"in the manifest?"}}
  M -->|no| E1["error: not found in manifest"]
  M -->|yes| V["readVirtualPath()<br/>pak if the scheme is mounted, else the file"]
  V --> K{{"type == node?"}}
  K -->|yes| P["Prefab: text in editor mode,<br/>binary in game mode"]
  K -->|no| T["findType(type)<br/>dispatch on Loader"]
  T --> S["insert into the cache"]
  P --> S
  S --> R
</pre>\endhtmlonly

The mutex is held for the whole miss, file read and parse included. That's what makes "check the cache, then insert"
atomic, so two threads asking for the same UID never build it twice. It also means one slow load blocks every other
load and save in the process. If you're writing a loader for something big, keep the load itself cheap and do the
expensive part later, after the asset object exists.

Every other type dispatches on its loader kind:

| `Loader` | The type's function gets | Used by |
|---|---|---|
| `raw` | The file's bytes | Scripts, schemas, most binary formats |
| `toml` | A parsed `toml::table` | Simple text configs |
| `schema_toml` | The table plus a `Handle<Schema>` resolved from its root `schema = "<uid>"` key | Data assets |

Schema resolution happens inline, still under the lock, because calling `load()` from there would deadlock. A missing
key, a key that isn't 11 characters, an unknown UID or a schema that won't parse all give an empty handle, and the data
loads without a schema.

These are the errors a load can log, so you can tell where it stopped:

| Message | Meaning |
|---|---|
| `Asset with UID ... not found in manifest` | The UID isn't indexed: no `.meta`, or the database hasn't been rebuilt |
| `Could not resolve virtual path: ...` | The scheme isn't registered (an extension's mount that isn't loaded, say) |
| `Pack mount '...://' does not contain '...'` | A packed game whose pak is missing the file |
| `No loaded module provides asset type '...'` | The extension that defines the type isn't loaded |
| `Failed to parse TOML asset ...` / `Failed to load asset ...` | The loader threw; the exception text follows |
| `Failed to create asset of type '...'` | The loader returned null |

`Handle<T>::get()` is an unchecked `static_cast`. The type was checked when the typed handle was made, and the engine
doesn't pay for the check again on every access.

## An asset's life in the cache

\htmlonly<pre class="mermaid">
stateDiagram-v2
  direction LR
  [*] --> Cached: load() miss
  Cached --> Unused: last Handle released
  Unused --> Cached: load() hit
  Unused --> [*]: clearUnusedAssets()
  Cached --> Pending: mtime changed (editor)
  Pending --> Cached: reload in place
  Pending --> Retired: replaced by a new object
  Retired --> [*]: no handles left, next sweep
  Cached --> [*]: module unloads (evictTypes)
</pre>\endhtmlonly

Releasing the last handle doesn't free anything. The object stays in the cache with a reference count of 0 until
`clearUnusedAssets()` runs, which happens every `assets.unload.interval` seconds and whenever someone sends
`event::ClearUnusedAssets`. The editor sends it when a workspace closes. The interval is counted in raw time, so a
paused game still sweeps. Loading an unused asset again before the sweep is a cache hit.

Module unloads are the hard exit. At unload step 300 `evictTypes()` frees every asset of the module's types whether or
not anything still refers to them; @ref arch_modules explains why that's safe for nodes and what the warning means
for everything else. At process exit the manager frees unreferenced assets repeatedly until nothing changes, then
calls `Asset::setFreeingAll(true)` and leaks whatever is still referenced, so late handle releases from other statics
are harmless no-ops.

## Hot reload

Hot reload only exists in the editor's load mode (`SaveMode::editor`), and the engine skips it while a node owner
reports `isAdvancing()`, so assets don't change under a running game. Every `assets.hot_reload.interval` seconds
`pollModifiedAssets()` stats each loaded asset whose type can reload. The first time it sees an asset it only records
the mtime, so an edit made between the load and the first poll goes unnoticed until the file changes again. Any later
difference, older too (a git revert), queues the UID.

\note The `isAdvancing()` check counts every owner, and `World` doesn't override the default (`!isEditing()`), so it
reports itself as advancing even in the editor. If file edits aren't picked up while the editor is idle, that's the
first place to look.

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant Tick as Engine::tick (main)
  participant AM as AssetManager
  participant Bus as Event queue
  participant Own as Node owners
  Tick->>AM: pollModifiedAssets() every interval
  AM->>AM: stat each loaded asset, queue changed UIDs
  Tick->>AM: applyPendingReloads()
  Note over AM: phase 1, under the lock:<br/>re-read files, rebuild or rewrite
  AM-->>Tick: list of reloaded assets
  Note over AM: phase 2, no lock: send events
  AM->>Bus: AssetReplaced / ScriptAssetReloaded / AssetReloaded
  Tick->>Bus: PrefabAssetReloaded for prefabs
  Bus->>Own: next frame: rebind handles,<br/>reload scripts, rebuild instances
</pre>\endhtmlonly

`applyPendingReloads()` handles each file by type:

| Type | What happens | Events sent afterwards |
|---|---|---|
| `node` | A fresh `Prefab` is parsed and handed back; the cached one is left alone | `PrefabAssetReloaded`; worlds and workspaces rebuild their instances |
| `script` | The bytes are swapped inside the existing `Script` | `ScriptAssetReloaded`; owners reload the scripts that use it |
| `Reload::in_place` | `reload_in_place()` rewrites the live object | `AssetReloaded` |
| `Reload::replace` | A new object replaces the old in the cache; the old one moves to `retired_assets` | `AssetReplaced` (owners rebind `Handle` fields), then `AssetReloaded` |

A failed reload keeps the old object, logs, and isn't retried until the file changes again. Data assets are skipped
with a warning when the file no longer names the schema it was loaded with, which is usually a half-written save. The
editor's own saves go through `replacePrefab()`, which updates the cached prefab, drops any pending reload for it and
records the new mtime, so a save doesn't bounce back as a reload.

`event::PreviewAsset` is the editor's live preview while you edit a data asset: the bytes go straight into
`reload_in_place()` without touching the disk, followed by `AssetReloaded`.

### The knobs

All in the `assets` settings group:

| Key | Default | Range | Effect |
|---|---|---|---|
| `assets.hot_reload.enabled` | true | | Turns polling off entirely |
| `assets.hot_reload.interval` | 1.0 s | 0.1 to 60 | Time between polls |
| `assets.unload.interval` | 30.0 s | 0 to 3600 | Time between unused-asset sweeps; 0 never sweeps |
| `assets.import.skinned_bounds_padding` | 1.5 | 1 to 4 | Read by extensions' mesh importers |
| `assets.materials.max_parent_depth` | 16 | 1 to 64 | Read by extensions' material systems |

## Formats

Every file format the pipeline reads or writes (`.meta`, UIDs, text and binary `.tnode`, `.pak`, `game.db`) is
documented byte by byte on its own page: @subpage arch_assets_formats.

## Baking

Baking runs from the editor's Build menu in the C# app (`CompileGame` in `Workspace/MainWindowViewModel.cs`), calling
into the engine where it needs to.

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  src [label="assets/ (text .tnode,\n.toml, .lua, ...)"];
  stage [label=".toast/pack_stage/assets\n(.meta and .d.lua skipped)"];
  baked [label="prefabs baked to binary\n(toast_bake_asset)"];
  pak [label="build/assets.pak"];
  cfg [label="config/*.toml +\nextension manifests"];
  cpak [label="build/configs.pak"];
  gdb [label="build/game.db"];
  src -> stage -> baked -> pak [label=""];
  cfg -> cpak [label="ToastSettings.Cook"];
  pak -> gdb [label="listed in paks"];
}
@enddot

1. Copy the engine runtime and every extension into `<project>/build`.
2. Bake settings into `configs.pak`, with each extension's manifest inside it.
3. Copy baked caches (irradiance, probes, shaders) into `build/cache`.
4. For each content database, stage its files into `.toast/pack_stage`, bake every prefab to binary with
   `toast_bake_asset` (an export of the editor extension that saves with `SaveMode::game`), and run
   `packer <stage> <db>.pak`. The same for core content.
5. Write `game.db`.

Only prefabs are baked. Data assets stay TOML, schemas stay JSON and scripts stay Lua source inside the paks, and their
loaders read them the same way in both modes. @ref tools_packer covers the packer, and @ref arch_run_modes covers how
the player opens the result.

## Where to start reading the code

| To understand | Open |
|---|---|
| The manifest, the cache, `load()`, hot reload, `openDatabase()`, eviction | `engine/src/toast/assets/asset_manager.cpp` |
| `AssetTypeInfo`, `Loader`, `Reload`, `registerType()` | `engine/src/toast/assets/asset_type.hpp`, `asset_registry.cpp` |
| The engine's own types (`schema`, `script`, `data`) | `engine/src/toast/assets/core_asset_types.cpp` |
| `Handle<T>` and the free functions (`assets::load`) | `engine/src/toast/assets/assets.hpp` |
| `Handle<T>` fields in reflection | `engine/src/toast/assets/asset_field_access.hpp` |
| Prefabs, text and binary | `engine/src/toast/assets/prefab.cpp` |
| Mounting a pak | `engine/src/toast/assets/pack.cpp`, and `tools/asset_packer/pack/` for the format |
| The settings in the `assets` group | `engine/src/toast/assets/asset_params.hpp` |
| URI schemes and mounts | `engine/src/toast/uri_handler.cpp` |
| The editor's index, `.meta` files, `game.db` | `toast-editor/app/Assets/AssetStore.cs`, `MetaFile.cs` |
| Building a game for shipping | the build commands in `toast-editor/app/Workspace/MainWindowViewModel.cs` |

Next: @ref arch_reflection

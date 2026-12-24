@page scripting_nodes_assets Assets from Lua

@tableofcontents

Every asset a script touches (a data table, a curve, a prefab, a texture an extension defines) reaches Lua as the same
kind of value: an asset handle. This page covers where handles come from, what you can do with one, and how data
assets turn into Lua values.

## Where handles come from

| Source | Example | Notes |
|---|---|---|
| An asset script variable | `M.stats = Schemas.EnemyStats`, filled in the inspector | The usual way. Loaded with the prefab, typed, and saved per node (@ref scripting_vars) |
| An asset field of a node | `self.mesh` on a node with a `Handle<Mesh>` field | Read like any reflected field |
| `toast.load(uri)` | `toast.load("assets://enemies/grunt.toml")` | By URI, at runtime |
| A data asset field holding an asset | `stats.drop_table` | Data fields of type asset come back as handles |
| An extension function | whatever it returns | |

Prefer the first. An asset picked in the inspector survives renames and moves (it's stored by UID), shows up in the
editor's dependency tracking, and is loaded before your script runs. A URI string in code breaks silently when
someone moves the file.

## What a handle can do

| Method | Returns |
|---|---|
| `asset:hasValue()` | `true` when the asset is loaded. `false` for a missing file or an empty slot |
| `asset:path()` | The path the handle was made with, usually its URI |
| `asset:uid()` | Its UID as an integer, 0 for none |
| `asset:type()` | The asset type name: `"data"`, `"script"`, `"node"` for prefabs, an extension's type. Empty when not loaded |
| `asset:get(field)` | A top-level field of a data asset, or `nil` |
| `asset.field` | The same as `get`, for data assets |
| `tostring(asset)` | `Asset(<path> #<uid>)` |

Extensions add methods for their own asset types. The curves extension, for example, gives a curve `eval(t)` (returning a
number, `vec2` or `vec3` depending on the curve's dimension) and typed `eval1D`, `eval2D`, `eval3D`, plus
`dimension()`:

```lua
M.falloff = curves.Curve            -- picked in the inspector

function M:tick()
    if self.falloff:hasValue() then
        local strength = self.falloff:eval1D(self._t)
    end
end
```

Lookup order on a handle is: the built-in methods above, then methods an extension registered for the asset's type, then
data fields. So a data field named `path` is only reachable with `get("path")`.

A handle keeps its asset loaded for as long as Lua holds it, including in a local that the garbage collector hasn't
collected yet. That's rarely a problem, but it's why an asset can stay in memory a little after the last script
stopped using it.

## Data assets

A data asset is a TOML file checked against a schema (@ref manual_data_schemas). Its top-level fields read straight
off the handle:

```toml
# assets/enemies/grunt.toml
schema = "DcXGbn1wQ4w"        # the schema's UID; the editor writes it
max_health = 120
speed = 3.5
tint = [1.0, 0.2, 0.2]
drops = ["coin", "coin", "ammo"]
```

```lua
M.stats = Schemas.EnemyStats

function M:init()
    local stats = self.stats
    if not stats:hasValue() then return end
    self._health = stats.max_health          -- 120
    self._speed = stats.speed                -- 3.5
    for _, item in ipairs(stats.drops) do    -- a fresh table each read
        print(item)
    end
end
```

How each schema type comes out:

| Schema type | Lua value |
|---|---|
| bool, int, float, string | `boolean`, integer, number, `string` |
| vec2, vec3 | `vec2`, `vec3` |
| color3, color4 | `color3`, `color4` |
| asset | An asset handle |
| node | A node handle, found with `find()` from the node whose script is reading; `nil` if not found or outside a script call |
| object | A fresh table of its fields |
| array | A fresh Lua array |

Objects and arrays are copies. Editing the table you got doesn't change the asset, and reading the field again gives
a new table, so read it once and keep the local if you use it in a loop.

Data assets are read-only from Lua. Assigning a field raises
`Asset '<path>' (data) is read-only; field 'max_health' cannot be assigned from Lua`. Keep mutable state in your
script and treat the asset as the starting values.

When the TOML file changes, the data asset reloads in place, so the next read returns the new value. Values you
copied into `self` in `init` don't change until the script reloads or the node restarts.

## Autocomplete for data

`data_schemas.d.lua` declares one class per schema, so with `M.stats = Schemas.EnemyStats` the language server knows
`self.stats.max_health` is an integer (@ref scripting_overview_autocomplete). The file is rewritten 250 ms after a
schema changes.

## Asset fields on nodes

A reflected `Handle<T>` field on a C++ node reads as a handle and accepts one on assignment. The handle's type is
checked against `T`: assigning a data asset to a texture field raises an error like
`expected Asset<texture>, got Asset<data>`. The expected type is the C++ class name in snake case (`MeshData` is
`mesh_data`, and `Prefab` is `node`). Assigning `nil` empties the field, the same as clearing it in the inspector;
nothing is loaded for an empty handle.

Back to @ref scripting_nodes. Next: @ref scripting_events

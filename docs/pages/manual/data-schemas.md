@page manual_data_schemas Data assets and schemas

@tableofcontents

Most of a game's numbers don't belong in code. Weapon damage, enemy health, mission objectives, how far a
grenade flies: designers want to change them without a rebuild, and you want them checked so a typo doesn't turn
into a crash. Toast Engine does this with two kinds of file. A **schema** (`.schema.json`) says which fields exist, their
types, defaults and limits. A **data asset** (`.toml`) names a schema and fills in values. The engine loads the pair
into an `assets::Data`, the editor gives you a form for it, and Lua gets autocomplete for its fields.

@image html data_schemas_generic_editor.svg "C4.toml in the Data Editor. (1) The schema it names, weapon.schema. (2) The top-level fields, with the s unit on Equip Time. (3) attack, a definition, drawn as its own card; Explosion Radius is there because mode is c4"

How the two files and the result relate:

@dot
digraph data_schema {
  rankdir=LR;
  node [shape=box, fontname="Helvetica", fontsize=10];
  json [label="weapon.schema.json\n+ weapon.schema.json.meta (uid DcXGbn1wQ4w)", shape=note];
  toml [label="C4.toml\nschema = \"DcXGbn1wQ4w\"", shape=note];
  schema [label="assets::Schema\nfields, defaults, limits"];
  data [label="assets::Data\nroot DataValue tree"];
  editor [label="editor\ngeneric form"];
  lua [label="Lua\nSchemas.Weapon\n+ data_schemas.d.lua"];
  json -> schema [label="parsed once, cached"];
  toml -> data [label="TOML parsed"];
  schema -> data [label="shapes: defaults,\ncoercion, clamps"];
  schema -> editor;
  schema -> lua;
  data -> editor;
}
@enddot

## A schema

A schema is ordinary [JSON Schema](https://json-schema.org/understanding-json-schema/) with a few `x-toast-*` keys
on top. Here is a cut-down version of the weapon schema from our game:

```json
{
  "title": "Weapon",
  "properties": {
    "name":       { "x-toast-type": "string", "default": "Unnamed Weapon", "description": "Display name" },
    "slot":       { "x-toast-type": "int", "default": 1, "minimum": 1, "maximum": 9 },
    "equip_time": { "x-toast-type": "float", "x-toast-unit": "s", "default": 0.4, "minimum": 0 },
    "attack":     { "x-toast-type": "attack" }
  },
  "definitions": {
    "attack": {
      "x-toast-discriminator": "mode",
      "properties": {
        "mode":   { "x-toast-type": "enum", "enum": ["hitscan", "melee", "explosive"], "default": "hitscan" },
        "damage": { "x-toast-type": "float", "default": 10, "minimum": 0 },
        "explosion_radius": { "x-toast-type": "float", "default": 4, "x-toast-variants": ["explosive"] }
      }
    }
  }
}
```

`x-toast-type` is the field's type, and it wins over the plain JSON Schema `type` when both are there. The names
it takes:

| `x-toast-type` | In the TOML | In C++ (`assets::DataType`) |
|---|---|---|
| `bool` | `true` | `bool_t`, a `bool` |
| `int` | `3` | `int_t`, an `i64` |
| `float` | `0.4` | `float_t`, an `f64` |
| `string`, `enum` | `"explosive"` | `string_t`, a `std::string` |
| `asset` | `"aB3dE5fG7hJ"` (a UID) | `asset_t`, a `toast::UID` |
| `node` | `"aB3dE5fG7hJ"` (a UID) | `node_t`, a `toast::UID` |
| `vec2`, `vec3` | `[1.0, 2.0, 3.0]` | `vec2_t`, `vec3_t` |
| `color3`, `color4` | `[1.0, 0.8, 0.6]` | `color3_t` (vec3), `color4_t` (vec4) |
| `object` | a `[table]` | `object_t` |
| a definition name | a `[table]` | `object_t` shaped by that definition |

Add `[]` for an array: `"asset[]"` is a list of asset UIDs. Without `x-toast-type`, the plain JSON types work too
(`boolean`, `integer`, `number`, `string`, `array` with `items`, `object` with `properties`).

The other keys the engine reads, per property:

| Key | Does |
|---|---|
| `default` | Filled in when the data file doesn't have the key. |
| `minimum`, `maximum` | Numbers are clamped into range on load. `exclusiveMinimum`/`exclusiveMaximum` are read too, but treated as inclusive. |
| `enum` | The strings an `enum` field may hold; the editor shows a dropdown. |
| `description` | Tooltip in the editor and doc comment in the Lua stubs. |
| `x-toast-asset-type` | Restricts an `asset` field's picker to one type, e.g. `"node"`. |
| `x-toast-node-type` | Restricts a `node` field to one node class. |
| `x-toast-variants` | The field only applies to these values of the definition's discriminator. |
| `x-toast-discriminator` | On a definition: which of its fields picks the variant (`mode` above). |
| `x-toast-type-switch` | The field's type depends on a top-level string field; see below. |
| `x-toast-unit` | Shown after the value in the editor. Display only. |

`$ref`, `oneOf`, `required` and the rest of JSON Schema's validation keywords are ignored. Keep them if your text
editor uses them for checking; the engine won't.

### Definitions, variants and type switches

`definitions` are reusable object shapes. A field whose `x-toast-type` is a definition name becomes an object with
those fields, and definitions can use other definitions. The weapon's `attack` is one shape with a `mode` field;
`x-toast-variants` tells the editor which fields to show for which mode, so a melee weapon's form doesn't list
explosion settings. The loader itself doesn't hide anything: every field is loaded with its default.

A type switch is for one field whose *type* changes with another field's value:

```json
"kind":  { "x-toast-type": "enum", "enum": ["speed", "tint"] },
"value": { "x-toast-type-switch": { "field": "kind", "cases": {
    "speed": { "type": "float", "default": 1.0 },
    "tint":  { "type": "color3" } } } }
```

The controlling field has to be a top-level string. If it's missing or matches no case, the switched field loads as
null with a warning.

Watch out for these:

- An `x-toast-type` the engine doesn't know becomes an object, silently, because it might be a definition name. If
  the definition doesn't exist you get `Struct type '...' not found in definitions for field '...'` and an empty
  object. A misspelled `"flaot"` lands here.
- A definition that contains itself, directly or through another definition, recurses until the stack runs out.
  There's no cycle check.
- Fields come out in alphabetical order, whatever order you wrote them in, because the JSON parser sorts keys.

## A data asset

A data file is TOML with one special key, `schema`, holding the schema's UID (from its `.meta`):

```toml
schema = "DcXGbn1wQ4w"
name = "C4"
slot = 6
equip_time = 0.400000006

[attack]
mode = "explosive"
damage = 150.0
explosion_radius = 2.5
```

Make one from the asset browser's Create menu and pick the schema in the editor; that writes the `schema` key for
you. A new data file starts as `schema = ""`.

When the file loads, the schema shapes it:

- The result holds exactly the schema's fields. Keys the schema doesn't declare are dropped.
- Missing keys get the schema's default, or null if there isn't one.
- Values are coerced to the declared type. Ints are accepted for floats, ints for bools; anything else logs a warning
  like `Expected float for field 'damage'; defaulting to 0.0` and uses a zero value. One bad field costs one value,
  never the whole asset.
- Numbers (`int`, `float`, and each component of `vec2`/`vec3`) are clamped to `minimum` and `maximum`.

A data file with no `schema` key, or one whose schema can't be found, loads every key as TOML typed it. That's handy
for scratch tables, but you lose the checking and the editor form.

The schema lookup can fail in several ways, and only some of them say so:

| The `schema` value | What you get |
|---|---|
| A UID of a schema in the manifest | The schema, parsed once and shared by every data asset that names it. |
| Not 11 characters (`""` in a fresh file, a path, a typo) | No schema, and no warning. |
| 11 characters but not in the manifest | No schema; `Schema UID <uid> not found in manifest (asset <path>)`. |
| A schema whose JSON doesn't parse | No schema; `Could not parse schema for asset <path>: <error>`. |

In every case the data still loads, schema-less. If a form in the editor suddenly shows raw keys instead of your
fields, this table is why.

## Reading data from C++

```cpp
#include <toast/assets/data.hpp>

auto weapon = assets::load<assets::Data>("assets://Weapons/C4.toml");
if (!weapon.hasValue()) {
	return;
}
const std::string name = static_cast<std::string>((*weapon)["name"]);
const assets::DataValue& attack = (*weapon)["attack"];
const f32 damage = attack["damage"].as<f32>();
const std::optional<i64> slot = (*weapon)["slot"].value<i64>();
```

Each value is an @ref assets::DataValue, which is a type tag plus the value. There are three ways to read one:

- `as<T>()` returns the value and asserts if the type is wrong. Two conversions are allowed: `f32` from a stored
  float and `std::string_view` from a stored string. Everything else needs the exact stored type: `i64` for ints,
  `f64` for floats, `toast::UID` for references.
- `value<T>()` returns `std::optional<T>`, `nullopt` (and a warning) on a mismatch. Use it when the file might not
  match.
- The explicit conversion operators (`static_cast<f32>(v)`, `static_cast<toast::UID>(v)`, ...) behave like `as<T>()`.

`operator[]` on a const object returns a shared null value with a warning when the key is missing; check `contains()`
first if missing is normal. Objects are small vectors of key and value, not hash maps, so lookups are linear. That's
fine for tuning tables and wrong for ten thousand keys.

@warning `operator[]` has two versions and they behave differently on a missing key. On a const `Data` (or a const
`DataValue`) you get a shared null value and a warning. On a non-const one, which is what `*weapon` gives you on a
plain handle, the missing key is quietly *added* as null, and the following `as<T>()` asserts. Reading through a
const reference (`const assets::Data& w = *weapon;`) gets you the warning instead of a new key.

### Changing values from code

A `DataValue` can be written as well as read. Assign a `bool`, `int`, `i64`, `f32`, `f64` or `std::string` to it;
build containers with `DataValue::makeObject()` and `DataValue::makeArray()`, then `set(key, value)`, `push(value)`
and `remove(key)`. `items()` gives you an object's key and value pairs to walk, and `size()` counts either kind.

```cpp
auto weapon = assets::load<assets::Data>("assets://Weapons/C4.toml");
(*weapon)["slot"] = 7;
(*weapon)["attack"]["damage"] = 200.0;
assets::save(weapon.uid());    // writes the TOML back, see Saving below
```

Writes skip the schema: nothing clamps or type-checks a value you assign. The next load from disk does, so a value
out of range survives in memory and is clamped the next time the file is read. Changing a data asset at runtime
also changes it for everyone holding a handle to it, since there's one object per asset.

Don't keep references into a `Data` across frames. Data reloads in place when the file changes (see
@ref manual_assets "hot reload"), which rebuilds the tree and invalidates them. Read the values you need into your own
members, and do it again on `event::AssetReloaded`.

### Typed data assets in an extension

When an extension wants a real C++ type with a generic editor, it derives from `assets::Data` and uses the
`schema_toml` loader. The physics extension's destruction materials work this way:

```cpp
class [[ToastAsset(Extension(".tdm"), Loader(schema_toml), Reload(in_place), Creatable, Editor("generic"))]]
    PHYSICS_API DestructionMaterial : public assets::Data {
public:
	explicit DestructionMaterial(const toml::table& table, assets::Handle<assets::Schema> schema = {})
	    : assets::Data(table, std::move(schema), assets::Data::keep_all_keys) { readFields(); }

	static auto load(const toml::table& table, assets::Handle<assets::Schema> schema)
	    -> std::unique_ptr<DestructionMaterial> {
		return std::make_unique<DestructionMaterial>(table, std::move(schema));
	}

	auto type() const -> std::string_view override { return "destruction_material"; }

protected:
	void onReloaded() override { readFields(); }

private:
	void readFields();    // copies m_root into typed members
};
```

`keep_all_keys` keeps every key in the file and only applies the schema's clamps, without filling defaults or
coercing, so the class reads raw values and applies its own defaults. `onReloaded()` runs after every hot reload.
Extensions ship the schema in their `assets` folder and point at it with `Schema("core://...")` in the attribute.

## Reading data from Lua

Every schema in the project gets a name, made PascalCase from its file name: `weapon.schema.json` becomes
`Weapon`, `MissionData.schema.json` stays `MissionData`. Two schemas with the same file name in different folders
get `_<uid>` added to the second. Scripts see them as type markers under `Schemas`:

```lua
---@class ObjectiveManager : Node
local M = {}

M.mission = Schemas.MissionData    -- an inspector slot for a data asset
```

A script variable set to a schema marker shows up in the inspector as a slot for a data asset, and at runtime the
asset reads like a table: `self.mission.name`, `weapon.attack.damage`. To the engine every `Schemas.X` marker is the
same plain `data` marker; the name is there for you, the editor and the language server. See @ref scripting_vars for
script variables in general.

For autocomplete, the editor asks the engine to write `.toast/lua/data_schemas.d.lua`, one LuaLS class per schema
(`Schemas.Weapon`) with a class per nested object (`Schemas.Weapon.Attack`). It regenerates the file 250 ms after any
`.schema.json` in the project changes. A schema that doesn't parse leaves the previous stubs in place.

### When the schema itself changes

Schemas reload by replacement, data assets reload in place, and a loaded data asset keeps the schema object it was
built with. Put together: edit `weapon.schema.json` while a weapon is loaded, and the weapon keeps its old shape,
even if you then touch the TOML (an in-place reload rebuilds the values but keeps the same schema). The new schema
applies once the data asset is freed and loaded again. In the editor, closing and reopening the project is the
blunt way to be sure; the generic data editor and the Lua stubs pick up the new schema straight away, so the form
and your loaded game data can disagree for a while.

## Saving

When the editor saves a data asset it writes the `schema` key and every non-null value back as TOML. Saving a data
asset with no schema still writes it, with an error in the log. (`Data` can also write BSON for shipped games,
but baking doesn't use that path: data files ship as TOML.) Two things
surprise people the first time:

- Keys come out in alphabetical order, not schema order and not the order you typed. toml++ tables are sorted maps.
- Floats pass through single precision on the way, so `0.4` can come back as `0.400000006`. It's the same `f32`.

Comments in a hand-written data file don't survive an editor save either. If you maintain a file by hand, keep
saving it by hand.

## Your own binary formats

Data assets are for things people edit. For bulk data a tool writes (meshes, voxel grids, baked lighting) you want a
binary format and a raw loader. `assets::_detail::Reader` and `assets::_detail::Writer` in
`toast/assets/binary_io.hpp` are the small helpers our extensions use:

```cpp
assets::_detail::Reader reader(bytes);
const auto version = reader.read<u16>();
auto name = reader.readString();
auto weights = reader.readArray<f32>();
if (reader.overflowed()) {
	return nullptr;    // truncated file
}
```

Strings and arrays carry a `u32` count. Reading past the end doesn't throw; it returns zeros and sets a sticky
overflow flag you check once at the end. Values are copied in host byte order, which is little-endian on everything we
ship, so the files aren't portable to a big-endian machine. That hasn't come up.

Prefabs have their own binary form for shipped games, baked from the text `.tnode` at build time. It's described,
along with the pack format, on @ref arch_assets.

Next: @ref manual_settings

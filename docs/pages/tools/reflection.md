@page tools_reflection The reflection generator

@tableofcontents

C++ can't list a class's fields at run time, and the engine needs to: the
inspector shows them, prefabs save them, Lua reads and writes them, and the
console prints them. So before each compile, a separate program reads your
headers and writes that information out as C++ and JSON. That program is
`reflection_generator`, a C# (.NET 8) command-line tool in
`tools/reflection_generator`. It parses headers with
[tree-sitter](https://tree-sitter.github.io/tree-sitter/) and renders its
output through [Scriban](https://github.com/scriban/scriban) templates.

You don't run it yourself. The `toast.reflect` xmake rule runs it in
`before_build` of every module (see @ref tools_xmake). This page is the
reference for what it understands. @ref manual_reflection explains how to use
reflection from code, and @ref arch_reflection walks through the generated code
end to end.

One run of the tool, from the folders it's given to the files it leaves behind:

@dot
digraph {
  rankdir=LR; newrank=true;
  node [shape=box, fontname=Helvetica, fontsize=10, style=rounded];
  edge [fontname=Helvetica, fontsize=9];

  in [label="--input src/\n(any depth)", shape=folder];
  find [label="HeaderFinder\n*.hpp containing ToastNode,\nEvent<, ToastStruct, ToastAsset\n(sorted, ordinal)"];
  strip [label="ExportMacros.Strip\ndrop XYZ_API and\n__declspec(dllexport/dllimport)"];

  subgraph cluster_parse {
    label="tree-sitter, one parse per kind"; fontname=Helvetica; fontsize=10; style=dashed;
    np [label="NodeParser\n+ Validation"];
    ep [label="EventParser"];
    sp [label="StructParser\nstructs"];
    ap [label="StructParser\nassets"];
  }

  model [label="model\nNodeType, EventType,\nStructType, AssetType", shape=cylinder];
  db [label="reflect.json\n(header order)", shape=note];
  sort [label="InheritanceOrder.Sort\nparents first"];
  tpl [label="Scriban templates\n(embedded, or Templates/\nnext to the exe)"];
  hpp [label="<class>.generated.hpp\nper node", shape=note];
  cpp [label="reflect.generated.cpp\nregisterModuleTypes()", shape=note];
  lua [label="types.d.lua\nevents.d.lua", shape=note];

  in -> find -> strip;
  strip -> np; strip -> ep; strip -> sp; strip -> ap;
  np -> model; ep -> model; sp -> model; ap -> model;
  model -> db;
  model -> sort -> tpl;
  tpl -> hpp; tpl -> cpp; tpl -> lua;
}
@enddot

Every box on the right goes through the same "write only if the bytes
changed" check. The first validation failure stops the whole run, before
anything is written.

## What it reads

A header is only parsed when all of these hold:

- it's under one of the `--input` folders (any depth)
- its name ends in `.hpp`; a type declared in a `.h` or `.cpp` is never seen
- its text contains `ToastNode`, `Event<`, `ToastStruct` or `ToastAsset`

The last check is a plain text search, so a header that only mentions
`ToastNode` in a comment gets parsed and produces nothing. That's harmless.

Export macros go before parsing. tree-sitter doesn't know `GAME_API` is a macro
and would misread `class [[ToastNode]] GAME_API Foo`, so any all-caps word
ending in `_API` followed by whitespace is stripped from the text, along with
`__declspec(dllexport)` and `__declspec(dllimport)`.

The namespace recorded for a type is the **innermost** `namespace` block around
it. `namespace game::enemies { ... }` gives `game::enemies`, but
`namespace game { namespace enemies { ... } }` gives just `enemies`, and the
generated code then can't name your type. Use the one-line form.

Attributes are ordinary C++11 attributes. Compilers ignore ones they don't
know (MSVC warns, and the engine's build turns those warnings off with
`/wd5030` and `/wd5222`), so `[[Reflect, Name("Speed")]]` is legal C++ that only
this tool gives meaning to. Several lists add up: `[[Reflect]] [[Name("A")]]` is
the same as `[[Reflect, Name("A")]]`. String arguments lose their quotes, and
nothing is evaluated: `Range(0, MAX_SPEED)` stores the text `MAX_SPEED`, which
the editor then can't use.

## Node classes

```cpp
namespace game {

class [[ToastNode, Icon("Timer"), Color("Orange")]] GAME_API Spinner : public toast::Node3D {
public:
    [[Reflect, Name("Speed"), Unit("°/s"), Range(0.0, 720.0)]]
    f32 speed = 90.0F;

    [[Reflect, Button("Reset")]]
    void reset();

    toast::signals::Signal<f32> turned;    // signals need no attribute

    void tick();                           // found by name, no attribute
};

}
```

It has to be `class`. A `struct [[ToastNode]]` is silently ignored. The parent
is the first base class, written plain or qualified. A templated base
(`Base<T>`) isn't recognized, and the node ends up with no parent at all. Later
bases (mixins, interfaces) are ignored.

| On the class | Effect |
|---|---|
| `ToastNode` | Marks the class as a node type. Required. |
| `Icon("name")` | Icon the editor shows for the node type: a file name from the editor's `Resources/node_icons` (Godot's icons). Inherited from the parent type when absent. |
| `Color("...")` | Icon tint, one of the theme's accent keys (`Red`, `Green`, `Blue`, `Magenta`, `Orange`, `Yellow`, `Cyan`, `Beige`). |
| `Hidden` | Left out of the editor's node picker. The type still exists, still registers and still gets Lua stubs. |
| `Interface` | Abstract: the generated factory is `nullptr`, so nothing can create one. Its reflected fields are still inherited by subclasses. |

Members are found at any depth in the class body, and access level doesn't
matter. Private fields are reached through generated accessors that use
explicit template instantiation, so you don't need `friend` declarations.

## Fields

A data member is reflected when it has `[[Reflect]]`. Everything else on the
field is an option. The generator passes most options through untouched into
the field's attribute map, and the engine or the editor decides what they mean,
so this table says who reads each one.

| Attribute | Read by | Effect |
|---|---|---|
| `Reflect` | generator | Reflect this field. Required. |
| `Name("Label")` | editor | Inspector label, instead of the member name prettified. |
| `Group("G")` | generator, editor | Puts the field in a collapsible inspector section. |
| `Subgroup("S")` | generator, editor | A section inside its `Group`. Ignored without a `Group`. |
| `Range(min, max)` | editor | Bounds for the inspector's number box. Nothing clamps the value at run time. |
| `Slider(min, max)` | editor | Like `Range`, drawn as a slider bar. Int and float fields only. |
| `Unit("m")` | editor | Unit suffix shown after the value. |
| `Color` | generator, engine, editor | A `vec3` or `vec4` becomes a color picker, and `color3`/`color4` in Lua. |
| `Enum("A", "B", ...)` | generator, editor | Dropdown for an integer or enum field. Values count from 0, or spell them out as `Enum("Low=1", "High=4")`; don't mix the two forms. Also switches the accessor to `EnumFieldAccess`. |
| `Options` | editor, engine | A `std::string` field becomes a dropdown whose entries come from the node's `inspectorOptions(field_name)` override. |
| `Layers("partner")` | editor | An integer layer mask, drawn as layer checkboxes and linked to the named partner field. |
| `LayersExcluded` | editor | The partner side of a `Layers` pair. |
| `ReadOnly` | engine, editor | Shown but not editable, and **not saved** in prefabs. For values the node computes. |
| `InspectorNoModify` | editor | Shown but not editable. Unlike `ReadOnly`, it's still saved. |
| `NoSerialize` | engine, editor | Editable but never saved, and not copied when nodes are duplicated. |
| `Hidden` | generator, engine, editor | Not in the inspector, not in the Lua stubs, not in the console's field list. It's still saved. |
| `Tooltip("...")` | editor | Hover text. Only shown for asset importer settings today. |

A few things decide how a field behaves without any attribute:

- `Signal<...>` members are picked up as signals, with or without
  `[[Reflect]]`.
- A `std::vector<T>` field is an array of whatever `T` is.
- `Handle<T>` fields are asset references and `Box<T>` fields are node
  references. Both show up as pickers.
- A field inside an inline `struct { ... } x;` is skipped.

The field's widget comes from its type text. These are recognized, with or
without a leading `toast::`, `std::` or `glm::`:

| Type | Kind |
|---|---|
| `bool` | bool |
| `int`, `i8`...`i64`, `u8`...`u64`, `int32_t` and friends, `isize`, `usize` | int |
| `float`, `f32` | float |
| `double`, `f64` | double |
| `string` | string |
| `UID`, `Handle<T>`, `Box<T>` | uid |
| `vec2`, `vec3`, `vec4` | vector |
| `quat`, `quaternion` | quaternion |

Anything else falls through to int. That includes enums (correct, they travel
as integers) but also aliases and other namespaces: `math::vec3` or a
`using Tint = vec3;` compiles fine and gets the wrong widget. Write the plain
type.

\warning `Units("m")` (with an s) is not an attribute anything reads. It's a
common typo, and it fails silently.

## Methods

| Attribute | Effect |
|---|---|
| `Reflect` | Callable through reflection: from Lua (`node:reset()`), from `NodeInfo::call`, and as a signal target. Declared or defined inline; trailing return types work. |
| `Button("label")` | An inspector button. The method must return `void` and take no parameters, or the editor ignores it. An empty label uses the prettified method name. |
| `EditorAction("name")` | With `Button`, the button runs a named editor action instead of calling into the engine. |

Overloads collapse: the first declaration with a given name wins, and the rest
are skipped without a warning. Give reflected methods distinct names.

### Lifecycle methods

These are detected by name, with no attribute. Declaring one is what tells the
engine to call it, and a node that doesn't declare `tick` is never ticked.

`load`, `save`, `editorTick`, `init`, `destroy`, `begin`, `end`, `onEnable`,
`onDisable`, `earlyTick`, `tick`, `fixedTick`, `lateFixedTick`, `lateTick`

Only methods the class declares itself count, not inherited ones. They're
called with no arguments, so `void tick(f64 dt);` won't compile in the
generated code; read the frame time from the engine instead. What each one is
for is on @ref manual_ticking.

## Structs: `[[ToastStruct]]`

```cpp
struct [[ToastStruct]] Score {
    i32 points = 0;
    f32 multiplier = 1.0F;
};
```

A struct marked this way crosses into Lua as a table with the same keys, so
`Score` works as an argument or return value of a Lua function you register.
Every non-static data member counts, with or without `[[Reflect]]`. Nested
structs work too (the asset importer settings below are one).

The Lua stubs get a class for it, so the language server knows the keys:

```lua
---@class Score
---@field points integer
---@field multiplier number
```

and anything that takes or returns a `Score` is typed with it, instead of
`any`. Comments on the struct and its members end up above those lines, see
[Comments](#tools_reflection_comments).

Keep these to plain values. Only the first declarator is read, so `int a, b;`
gives you `a` alone, and the `*` of a pointer member is lost from the recorded
type.

## Assets: `[[ToastAsset(...)]]`

```cpp
class [[ToastAsset(Extension(".tnote"), Name("Note"), Icon("sticky-note"), Category("Dummy"))]] DUMMY_API Note
    : public assets::Asset { ... };
```

The generator writes the asset type's registration for you. The options go
inside `ToastAsset(...)`:

| Option | Default | Meaning |
|---|---|---|
| `Extension(".x")` | none | File extensions; repeat it or pass several. |
| `Sources(".glb", ...)` | none | Source files the importer accepts. |
| `Outputs(...)` | the type id | Asset types the importer can write. |
| `Loader(raw)` | `raw` | `raw` (bytes), `toml` (a parsed table) or `schema_toml` (a table plus its schema). Picks which `load()` signature is called. |
| `Reload(in_place)` | `in_place` if the class has `reload()`, else `replace` | Hot reload policy. |
| `Type("id")` | snake_case class name | The asset type id. `type()` must return the same string. |
| `LuaName("X")` | class name | Name of the type in Lua. |
| `Name`, `Icon`, `Color`, `Chip`, `Category` | | Asset browser display. |
| `Editor("generic")` | `schema` for `schema_toml`, else `generic` | Which asset editor opens it. |
| `Schema("...")` | none | Schema for the generic editor. |
| `Creatable` | set if `create()` exists | Shows in the asset browser's Create menu. |
| `ReadOnly` | off | The editor won't edit or save it. |

The hooks are found by name: `load` (needed in practice, the generated code
always calls it), `reload`, `create`, `import` and `thumbnail`. A nested struct
named exactly `ImportSettings` becomes the importer's settings, filled from the
editor's import JSON by field name. Signatures aren't checked here; a hook
with the wrong one fails to compile in the generated registration. The asset
side is covered properly on @ref manual_assets.

## Events

Events need no attribute. Any struct or class that derives from itself through
`Event<Self>` (or `event::Event<Self>`) is picked up:

```cpp
struct PlayerDied : event::Event<PlayerDied> {
    PlayerDied(toast::Box<toast::Node> who, int lives) : who(who), lives(lives) { }
    toast::Box<toast::Node> who;
    int lives;
};
```

An event is **supported** in Lua when every field has a Lua type: numbers,
`bool`, `std::string`, vectors and quaternions, `UID`, `Handle<T>`,
`Box<Node>` or `Node*`, enums declared in the same header, and `std::vector`s
of those. It's **sendable** from Lua when it's supported, every field is
public, and it can be built from its fields: no constructor, a default
constructor, or one that takes the fields in declaration order. One unsupported
field makes the whole event unsupported. It stays in `reflect.json` with a
`skip_reason`, but Lua never sees it. An enum from another header counts as
unsupported, so declare the enum next to the event if that bites.

@anchor tools_reflection_comments
## Comments

The Doxygen comments of your node classes, reflected fields, methods, signals,
structs and events go into the Lua stubs, so a script shows them on hover. From
the Pong example:

```cpp
/**
 * @brief Puts the ball back where it started and sends it off at the next fixed step.
 *
 * Safe to call from any node's tick: it only stores the request, and fixedTick()
 * (main thread, after every tick) acts on it.
 *
 * @param direction Negative serves to the left, positive to the right.
 */
[[Reflect]]
void serve(i32 direction);
```

becomes this in `types.d.lua`:

```lua
--- Puts the ball back where it started and sends it off at the next fixed step.
---
--- Safe to call from any node's tick: it only stores the request, and fixedTick()
--- (main thread, after every tick) acts on it.
---@source file:///C:/games/pong/lib/src/pong/ball.hpp:79:6
---@param direction integer Negative serves to the left, positive to the right.
function Ball:serve(direction) end
```

A comment above the declaration counts (`/** */`, `/*! */`, `///`, `//!`), and
so does a `///<` after it. For the `y` of `f32 x, y;`, write an `@var y` block
in the same class. Plain `//` comments are never copied.

| In the comment | In the stub |
|---|---|
| `@brief`, then the rest | The brief first, the details after a blank line |
| `@param`, `@return` on a method | The text of its `---@param` and `---@return` |
| `@param` anywhere else | A list item |
| `@c x`, `@p x`, `@ref x` | `x` as code; `@ref x "text"` gives the text |
| `@note`, `@warning`, `@deprecated`, `@throws`... | A paragraph with a bold label |
| `@code` | A fenced block, C++ unless it says otherwise (`@code{.lua}`) |
| `@see` | Kept when it's a web address, dropped otherwise |
| `@ingroup`, `@author`, `@tparam`, `@dot`... | Dropped |

A method is a function in the stub, because LuaLS only shows a description per
parameter on those. Two C++ names don't work there: a parameter called like a
Lua keyword gets an underscore (`end_`), and a method called like one
(`repeat`) stays a `---@field` with a `fun(...)` type.

### Go to Definition

The `---@source` lines send Go to Definition to the header. They only appear
with `--lua-sources`, which `toast.reflect` passes when `toast.lua_sources` is
set. `toast.extension` sets it, since an extension or a game is built on the
machine that uses it.

They hold an absolute `file:///` address with a line and a column. LuaLS also
takes a relative path, but reads it from the folder the stub is in, and the
editor copies the stubs to `.toast/lua`. The engine's own stubs are committed
and ship with the SDK, so they have no `---@source` lines: each class ends with
`Declared in` and the path to `#include` instead, and Go to Definition stops at
the stub.

\warning Don't publish the `out/lua` folder of an extension you built. It has
the paths of your machine in it.

## What each attribute turns into

You never have to read the generated code, but when something doesn't behave
the way you expect, the generated header is the fastest place to look. It's in
`build/<plat>/<arch>/<mode>/include/generated/<target>/`. The snippets below are
real output from the dummy game and the engine, trimmed where marked, except
the `Enum` one, which is what the template writes for a made-up `game::Door`.

### A reflected field

`[[Reflect]] i32 ticks = 0;` on `dummy::Counter` becomes two things. A tag type
and an explicit instantiation of `Robber`, which is what lets the code reach the
member even when it's private:

```cpp
namespace _detail {
	struct counter_ticks_tag { using type = i32 dummy::Counter::*; };
	template struct Robber<counter_ticks_tag, &dummy::Counter::ticks>;
}
```

and a `FieldInfo` entry with a getter and setter built on that tag:

```cpp
{
	.name       = "ticks",
	.type       = "i32",
	.value_type = FieldType::int_t,
	.attributes = {{}},
	.is_array   = false,
	.get        = &FieldAccess<dummy::Counter, i32, _detail::counter_ticks_tag>::get,
	.set        = &FieldAccess<dummy::Counter, i32, _detail::counter_ticks_tag>::set,
},
```

`.type` is the type exactly as you wrote it, and `.value_type` is the kind from
the type table under Fields above. The field also gets a `---@field
ticks integer` line in `types.d.lua`, and an entry with its default value text
(`"default": "0"`) in `reflect.json`.

### Options on a field

Every attribute other than `Reflect` lands in the `.attributes` map, sorted by
name, with its arguments as strings. From `toast::Node3D`:

```cpp
// [[Reflect, NoSerialize, Unit("m"), Group("World Transform")]] glm::vec3 world_position;
.attributes = {{{"Group", {"World Transform"}}, {"NoSerialize", {}}, {"Unit", {"m"}}}},
```

So `Name`, `Range`, `Slider`, `Unit`, `Tooltip`, `ReadOnly`, `NoSerialize` and
the rest generate no code of their own. They're data the engine and the editor
look up by name at run time. That's also why a misspelt one (`Units`) compiles
and does nothing.

### Group and Subgroup

These two change the layout. A field with a `Group` is left out of
`field_info` (the loose fields) and listed in a per-group table instead:

```cpp
inline static const std::array<const FieldInfo* const, 3> world_transform_group_fields = { {
	&_all_field_info[3],
	&_all_field_info[4],
	&_all_field_info[5],
} };
inline static const GroupInfo world_transform_group = {
	.name      = "World Transform",
	.fields    = world_transform_group_fields,
	.subgroups = world_transform_subgroups,
};
```

The `world_transform` part comes from the group name, lowercased with spaces
turned into `_`. That's the reason group names have to stay letters, digits and
spaces. `_all_field_info` still has every field in declaration order; the
groups only point into it.

### Enum

`Enum(...)` swaps the accessor. The field's getter returns the value as `i64`
(or `u64` for an unsigned underlying type) and the setter takes an integer back,
so the inspector and Lua can treat every enum the same way:

```cpp
.get = &EnumFieldAccess<game::Door, game::DoorState, _detail::door_state_tag>::get,
```

`Enum` on a `std::vector` doesn't swap the accessor. An array of enums is read
as an array of plain fields.

### Handle&lt;T&gt; fields

An asset handle is stored as a `Handle`, but travels as a `UID`. The accessor
does the conversion, and the generated header includes
`toast/assets/asset_field_access.hpp` to get it. From `toast::Node`:

```cpp
.type       = "assets::Handle<assets::Prefab>",
.value_type = FieldType::uid_t,
.get        = &AssetFieldAccess<toast::Node, assets::Handle<assets::Prefab>, _detail::node_m_source_prefab_tag>::get,
```

A `std::vector<Handle<T>>` uses `AssetArrayFieldAccess` instead.

### Signals

A `Signal<...>` member needs no attribute. Each one becomes a `SignalInfo`
whose function pointers are instantiations of the signal's own static
templates, plus the `typeid` of every argument so Lua and the editor can check
a connection. From `toast::Volume`:

```cpp
{
	.name       = "node_exited",
	.type       = "signals::Signal<Box<Node>>",
	.args       = {{&typeid(std::decay_t<Box<Node>>)}},
	.attributes = {{}},
	.get        = signals::Signal<Box<Node>>::get<toast::Volume, &toast::Volume::node_exited>,
	.connect    = signals::Signal<Box<Node>>::connect<toast::Volume, &toast::Volume::node_exited>,
	.disconnect = signals::Signal<Box<Node>>::disconnect<toast::Volume, &toast::Volume::node_exited>,
	.clear      = signals::Signal<Box<Node>>::clear<toast::Volume, &toast::Volume::node_exited>,
	.fire       = signals::Signal<Box<Node>>::fire<toast::Volume, &toast::Volume::node_exited>,
},
```

In the Lua stubs it's `---@field node_exited Signal1<Node>`.

### A reflected method

`[[Reflect]] auto score() const -> Score;` gets a typed invoker for C++
callers and a dynamic one that unpacks `std::any` arguments for Lua, signals and
inspector buttons:

```cpp
inline auto counter_method_score(void* obj) {
	return (static_cast<dummy::Counter*>(obj)->*Accessor<counter_method_score_tag>::member)();
}

inline std::any counter_method_score_dyn(void* obj, [[maybe_unused]] std::span<const std::any> args) {
	auto* self = static_cast<dummy::Counter*>(obj);
	return std::any{ (self->*Accessor<counter_method_score_tag>::member)() };
}
```

Each parameter becomes a `ParameterInfo` with its name, type, `typeid` and
default value text. In the dynamic invoker, a `Box<T>` parameter arrives as a
`Box<Node>` and is narrowed with `as<T>()`, a `Handle<T>` arrives as a `UID`
and is loaded through `assets::load`, and everything else is a
`std::any_cast` to the exact decayed type. Lua converts each argument from the
recorded parameter type before the call, so scripts don't notice. C++ code that
builds the `std::any` span itself does: an `i32` where the method takes `f32`
throws `std::bad_any_cast`. An empty `std::any` (Lua passes one for `nil` or a
missing argument) means "use the default", and the invoker substitutes the
default value text, cast to the parameter type.

`Button("Reset")` and `EditorAction(...)` only add entries to the method's
`.attributes` map. The editor finds them there.

### Lifecycle methods

Declaring `void tick();` gets you a plain function pointer and a bit in a set,
no attribute needed:

```cpp
inline void counter_tick(void* obj) { (static_cast<dummy::Counter*>(obj)->*Accessor<counter_tick_tag>::member)(); }

static constexpr TickFunctions tick_functions = {
	.list = TickFunctionList::tick,
	.tick = &_detail::counter_tick,
};
```

A node with none of them gets `.list = TickFunctionList::none` and never enters
the tick schedule.

### Interface and Hidden on a class

`Interface` drops the factory. `dummy::Shape` ends with:

```cpp
.construct  = nullptr,
.destroy    = nullptr,
.base_name  = "toast::Node3D",
```

`Hidden`, `Icon` and `Color` on a class generate no C++. They're written into
`reflect.json` under the node's `"attributes"` (`"Hidden": []`,
`"Icon": ["Timer"]`), and the editor reads them from there.

### ToastStruct

Each struct gets a field table and one registration call in
`reflect.generated.cpp`:

```cpp
// [[ToastStruct]] dummy::Score
static constexpr toast::lua::_detail::StructField k_struct_0_fields[] = {
	toast::lua::_detail::structField<dummy::Score, &dummy::Score::points>("points"),
	toast::lua::_detail::structField<dummy::Score, &dummy::Score::multiplier>("multiplier"),
};
// inside registerModuleTypes():
toast::lua::_detail::registerStruct<dummy::Score>("dummy::Score", k_struct_0_fields);
```

Unlike node fields, these take the member pointer directly, so a private member
in a `ToastStruct` won't compile. Keep them public.

### ToastAsset

The whole `AssetTypeInfo` is written for you, one lambda per hook the class
has. For `dummy::Note`, which has `load`, `reload`, `create` and `import`:

```cpp
// [[ToastAsset]] dummy::Note
using T = dummy::Note;
::assets::AssetTypeInfo info {
  .type = "note",
  .cpp_type = "dummy::Note",
  .lua_name = "Note",
  .loader = ::assets::Loader::raw,
  .reload = ::assets::Reload::in_place,
};
info.load_raw = [](std::vector<u8> bytes) -> std::unique_ptr<::assets::Asset> { return T::load(std::move(bytes)); };
info.reload_in_place = [](::assets::Asset& asset, std::vector<u8> bytes) {
	static_cast<T&>(asset).reload(std::move(bytes));
	return true;
};
info.create = [] { return T::create(); };
info.import = [](::assets::ImportContext& ctx, const nlohmann::json& json) -> ::assets::ImportResult {
	typename T::ImportSettings settings {};
	if (auto it = json.find("uppercase"); it != json.end()) {
		it->get_to(settings.uppercase);
	}
	return T::import(ctx, settings);
};
::assets::setHandleType<T>(info);
::assets::registerType(info);
```

`Extension`, `Name`, `Icon`, `Category` and the other display options don't
appear here. They go to the asset's entry in `reflect.json`, which the editor's
asset browser reads.

### Events

A supported event is registered with Lua field by field. The second template
argument is whether Lua may send it. From the engine's `AssetReloaded`:

```cpp
scripting::registerLuaEvent<event::AssetReloaded, true>("AssetReloaded",
	scripting::luaEventField<event::AssetReloaded>("uid", "toast::UID",
		[](const event::AssetReloaded& e) -> const auto& { return e.uid; },
		[](auto& e, auto&& v) { e.uid = std::forward<decltype(v)>(v); }),
	/* type, replaced ... */);
```

and gets a descriptor in `events.d.lua`:

```lua
---@field AssetReloaded EventDescriptor<AssetReloaded>
```

`--attribute <name>` adds a marker to every node of the module, the same as if
each class had it in its `[[ToastNode, ...]]` list. It's added after
validation, so a marker never trips the reserved-name checks.

## The command line

What `toast.reflect` passes for an extension with namespace `game`:

```
reflection_generator --database build/.../reflect/game/reflect.json
    --output build/.../include/generated/game --include-root <extension>/src
    --register-fn registerModuleTypes --module com.me.game --namespace game
    --api-macro GAME_API --lua-stubs .../types.d.lua --event-lua-stubs .../events.d.lua
    --lua-sources --input <extension>/src
```

Every flag takes `--flag value` or `--flag=value`.

| Flag | Default | Meaning |
|---|---|---|
| `--database <file>` | required | Where to write `reflect.json`. |
| `--output <dir>` | required | Folder for the generated C++. It must already exist. |
| `--input <dir>` | none | Folder searched for headers. Repeatable. |
| `--include-root <dir>` | none | Generated `#include` lines are relative to this. Without it, only the file name is used. |
| `--register-fn <name>` | `registerEngineTypes` | Name of the generated registration function. The rule passes `registerModuleTypes` for extensions. |
| `--api-macro <name>` | `TOAST_API` | Export macro on the explicit `nodeTypeInfo<T>` instantiations. |
| `--module <id>` | `engine` | Module id written to `reflect.json`. |
| `--namespace <name>` | `toast` | Module namespace written to `reflect.json`. |
| `--lua-stubs <file>` | off | Write node stubs (`types.d.lua`). |
| `--event-lua-stubs <file>` | off | Write event stubs (`events.d.lua`). |
| `--lua-sources` | off | Link both stubs to the headers with `---@source` lines. They're absolute paths, so leave it off for stubs that ship. Needs `--include-root`. |
| `--attribute <name>` | none | Marker attribute added to every node of the module. Repeatable. |
| `--split-typeinfo` | off | One `.type_info.cpp` per node. Nothing in the build uses it. |
| `-h`, `--help` | | Print the usage. |

## What it writes

| File | Contents |
|---|---|
| `<class>.generated.hpp` | One per node, named after the lowercased class name. The `Reflect<T>` specialization: field, signal, method and group tables, tick function flags, factory. |
| `reflect.generated.cpp` | Explicit `nodeTypeInfo<T>` instantiations, struct field tables, and the registration function. It registers every node with `NodeRegistry`, every supported event with Lua, every struct, and every asset type. |
| `reflect.json` | The module's type database: `module`, `nodes`, `events`, `structs`, `assets`. The editor reads it, so its keys are a contract. |
| `types.d.lua` | A LuaLS `---@class` per node, with fields, methods, signals and their comments. |
| `events.d.lua` | A LuaLS class per supported event, with its comments. |

Inspector order is loose fields first, then groups sorted by name, then
subgroups sorted by name inside each group. Sorting is ordinal, so capitals come
first: `"Physics"` sorts before `"armor"`. Declaration order only survives
inside a group.

Every file is written only when its bytes change (UTF-8 without a BOM, LF
line endings), so a build where you didn't touch a reflected header
recompiles nothing. Comments and line numbers only go into the two stubs: moving
a comment rewrites those, and none of the generated C++ or `reflect.json`. (The
sources that include the header still recompile, as after any edit.) On success, the last line in the build log reads
`refgen: generated N type(s) -> '<output>' (fn: registerModuleTypes)`. It's
only printed when stdout is a terminal.

\hood
The templates are embedded in the executable, but a `Templates/<name>.scriban`
file next to the exe overrides the embedded one. That's handy for trying a
change to the generated code without rebuilding the tool. Template variables
use snake_case (`node.qualified_name`), and strict mode is on, so a typo in a
template is an error instead of an empty string. Don't run `dotnet build`
inside `tools/reflection_generator` itself: the `obj/` and `bin/` folders it
leaves behind break the xmake build with duplicate assembly attributes. Use
`xmake build reflection_generator` from the repo root. `xmake test
reflection_checks/default` compares the stubs of a sample header with the ones
in `tools/reflection_generator/checks/expected`.
\endhood

## Errors and warnings

An error prints `error: <message>` on stderr and exits with 1, which fails the
build before the compiler runs. A .NET stack trace instead means a bug in the
generator, not in your header.

| Message | What it means |
|---|---|
| `--database is required` / `--output is required` | The flag is missing (followed by the usage). |
| `--output needs a value` | A flag is the last argument with no value after it. |
| `unknown argument '<arg>'` | A flag the tool doesn't know (followed by the usage). |
| `--input '<dir>' is not a directory` | The rule's `toast.reflect_input` names a folder that doesn't exist. |
| `--output '<dir>' is not a directory` | The output folder wasn't created. The rule creates it, so this only happens by hand. |
| `game::Spinner: reflected field 'm_name' uses a reserved engine member name (only toast::Node may)` | `m_uid`, `m_name`, `m_local_enabled`, `m_parent` and `m_source_prefab` belong to `toast::Node`, which saves them itself. Rename your field. |
| `game::Spinner: group name '~Debug' may not start with '~' (reserved)` | Groups starting with `~` are the engine's own inspector sections. |
| `cannot write '<path>': ...` | A generated C++ file couldn't be written. |
| `template <file>: ...` | A template failed to render, usually an override next to the exe. |
| `warning: no [[ToastNode]] headers found in the given --input directories` | Nothing matched. Normal for an extension with no reflected types. |
| `error reading '<header>': ...` | A header couldn't be read; the run carries on without it. Despite the word "error" it doesn't fail the build, and there's no `warning:` prefix. |
| `template '<name>' was not found in <dir>` | The embedded template is missing from the build of the tool. A broken `reflection_generator` build; rebuild it. |
| `tree-sitter could not parse the source` | tree-sitter returned no tree at all for a header. It's very rare; a syntax error normally still parses, just wrongly. |

A failure to write `reflect.json` or a stub file is a warning too, so the
compile still goes ahead.

## Rough edges

These are known and not fixed yet. All of them fail quietly, which is why
they're listed here.

- Two node classes with the same name in different namespaces get the same
  `<class>.generated.hpp` and overwrite each other.
- Group names become part of C++ identifiers (lowercased, spaces turned into
  `_`). Other punctuation breaks the generated code, so stick to letters,
  digits and spaces.
- Attribute arguments aren't escaped when they're written back into C++, so a
  a double quote or a backslash inside `Tooltip("...")` breaks the build.
- Template arguments are split on commas without looking at parentheses, so a
  `Signal<std::function<void(int, int)>>` is split wrongly.
- A repeated attribute keeps its first occurrence in some places and its last
  in others. `[[Reflect, Group("A"), Group("B")]]` puts the field in group `A`
  (the layout reads the first), while its attribute map, which the editor
  reads, says `B` (the map keeps the last). Don't repeat them.
- `events.d.lua` always declares `PhysicsBodyShape`, `BroadPhasePair`,
  `ContactPoint` and `ContactEventData`, in every module, because the template
  hard-codes them. They come from the physics extension and mean nothing anywhere
  else.
- The C++ written for `--split-typeinfo` uses `TOAST_API` instead of the
  `--api-macro` value.

Next: @ref tools_packer.

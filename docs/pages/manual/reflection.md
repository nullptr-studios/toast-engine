@page manual_reflection Reflection

@tableofcontents

C++ can't list a class's members at run time, and nearly everything in Toast Engine needs to. The inspector shows your
fields, prefabs save them by name, Lua reads `self.speed`, signals connect to methods by name, and the World calls
`tick()` without a vtable. All of that comes from one place: a code generator that reads your headers before the
compiler does and writes a description of every marked type.

You mark types with standard C++11 attributes. Compilers ignore attributes they don't know, so the markers cost
nothing in the build, and the generator finds them with a real C++ parser.

```cpp
class [[ToastNode, Icon("VehicleBody"), Color("Orange")]] GAME_API Vehicle : public toast::Node3D {
public:
	[[Reflect, Unit("kg"), Group("Chassis")]]
	f32 mass = 1200.0F;

	[[Reflect, Button("Reset to spawn")]]
	void resetToSpawn();

	signals::Signal<f32> crashed;

private:
	void tick();
};
```

That's a complete reflected node. The rest of this page is what each marker means, what you get back, and the rules
that catch people. The generator itself (its command line, its error messages, how it hooks into the build) is on
@ref tools_reflection, and @ref arch_reflection follows the generated code end to end.

Here's where one header goes, and who reads what comes out:

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  hdr [label="vehicle.hpp\n[[ToastNode]], [[Reflect]]"];
  gen [label="reflection generator\n(toast.reflect rule,\nbefore the compiler)", shape=component];
  ghpp [label="vehicle.generated.hpp\nReflect<Vehicle>"];
  gcpp [label="reflect.generated.cpp\nregisterModuleTypes()"];
  json [label="reflect.json"];
  lua [label="types.d.lua"];
  reg [label="NodeRegistry\n\"game::Vehicle\" -> NodeInfo", shape=cylinder];
  hdr -> gen;
  gen -> ghpp; gen -> gcpp; gen -> json; gen -> lua;
  ghpp -> gcpp [style=dashed, label="included"];
  gcpp -> reg [label="on module load"];
  reg -> world [label="lifecycle hooks"];
  reg -> prefabs [label="fields by name"];
  reg -> luarun [label="self.mass,\nnode:resetToSpawn()"];
  reg -> sig [label="connect by name"];
  json -> editor [label="inspector, Add Node menu\n(no DLL needed)"];
  lua -> luals [label="autocomplete"];
  world [label="World"]; prefabs [label="prefab load/save"]; luarun [label="Lua at run time"];
  sig [label="signals"]; editor [label="editor (C#)"]; luals [label="LuaLS in your editor"];
}
@enddot

The split matters when something looks wrong. The editor's inspector reads `reflect.json`, so it can be right while
the engine is still running an old DLL, and the other way round. After changing a header, rebuild (or recompile
extensions in the editor) and both catch up together.

## Marking a node type

Put `[[ToastNode]]` on a `class` (not a `struct`; the generator skips structs here) that derives from `toast::Node` or
any reflected node type. The first base is the parent type, and it must be a plain or qualified name, not a template.
Extra entries in the same attribute list change how the editor presents the type:

| Attribute | Effect |
|---|---|
| `Icon("name")` | Icon in the hierarchy and Add Node menu. A file name from the editor's `Resources/node_icons` (Godot's icon set), like `"BoxMesh"` or `"Camera"`. An unknown name falls back to the gray circle |
| `Color("name")` | Tint for the icon, one of the editor's accent keys: `Red`, `Green`, `Blue`, `Magenta`, `Orange`, `Yellow`, `Cyan` or `Beige`. Anything else (`"Purple"`, a hex string) is ignored and the icon stays gray |
| `Hidden` | Shown dimmed in the Add Node picker and can't be picked |
| `Game` | Shown in italics in the Add Node picker, to set your game's own types apart from engine and extension ones |
| `Interface` | Abstract: no factory is generated, so it can't be created; only subclasses can |

`toast::Volume` is both `Hidden` and `Interface`, which is the usual combination for a base class.

Write namespaces as `namespace game::nodes {`, not as nested blocks. The generator only reads the innermost
`namespace` block, so `namespace game { namespace nodes {` comes out as plain `nodes`.

## Lifecycle functions

These are found by name, with no attribute: `load`, `save`, `editorTick`, `init`, `destroy`, `begin`, `end`,
`onEnable`, `onDisable`, `earlyTick`, `tick`, `fixedTick`, `lateFixedTick` and `lateTick`. Only functions the class
itself declares count, they can be private, and they take no arguments. @ref manual_nodes has when each runs.

## Fields

Any data member marked `[[Reflect]]` is reflected, whatever its access level. Private is fine; you don't need a
`friend` either.

| Attribute | Effect |
|---|---|
| `Name("Label")` | Inspector label, instead of the field name made readable |
| `Group("G")`, `Subgroup("S")` | Collapsible sections in the inspector; also grouped in prefab files |
| `Unit("m")` | Unit suffix in the inspector |
| `Range(min, max)` | Clamps the inspector widget |
| `Slider(min, max)` | Like `Range`, drawn as a slider bar |
| `Color` | A color picker for a `vec3` or `vec4` |
| `Enum("A", "B", ...)` | A dropdown for an integer or enum field |
| `Options` | A dropdown for a string field, filled by your node's `inspectorOptions()` override |
| `ReadOnly` | Shown grayed out, not editable, and neither saved nor loaded |
| `InspectorNoModify` | Shown grayed out, but still saved |
| `NoSerialize` | Editable, but never saved or loaded |
| `Hidden` | Not shown in the inspector, the Lua stubs or the console's `node` listing; still saved |
| `Layers("partner")`, `LayersExcluded` | A pair of `u32` fields edited together as a physics layer mask |

Group names become C++ identifiers in the generated code, lowercased with spaces turned into underscores. Letters,
digits and spaces are safe. Punctuation breaks the build, and a leading `~` is reserved.

The field's type decides how it's stored and what widget it gets:

| C++ type | Stored as | Inspector |
|---|---|---|
| `bool` | bool | checkbox |
| `int`, `i8` to `u64`, `isize`, `usize`, enums | int | number, or dropdown with `Enum` |
| `f32` / `float` | float | number |
| `f64` / `double` | double | number |
| `std::string` | string | text, or dropdown with `Options` |
| `toast::UID`, `assets::Handle<T>`, `toast::Box<T>` | uid | asset or node picker |
| `glm::vec2`, `vec3`, `vec4` | vec | xyz fields, or color with `Color` |
| `glm::quat` | quaternion | Euler angles in degrees |
| `std::vector<T>` of any of those | array | list |

A type the generator doesn't recognize (an alias like `math::vec3`, an enum from another header) is treated as an
integer. It compiles, and then the inspector shows the wrong widget. Use the plain type names in the table, without
qualifiers other than `toast::`, `std::` and `glm::`.

Five member names are reserved for `toast::Node` itself: `m_uid`, `m_name`, `m_local_enabled`, `m_parent` and
`m_source_prefab`. Reflecting a field with one of them in your own type is an error.

## Methods and signals

Mark a method `[[Reflect]]` and it becomes callable by name: from Lua as `node:method(args)`, from C++ through
`Node::call()`, and as a target for signal connections made in the editor. With overloads, the first declaration wins.
Add `Button("Label")` to a `void` method with no parameters and the inspector shows a button for it. Add
`EditorAction("...")` as well and the button runs an editor action of that name instead of calling the engine.

### A call runs the whole chain

This one surprises people. A reflected method is called the way lifecycle hooks are: on *every* type in the
inheritance chain that declares a method of that name, root base first, and then on every script attached to the
node. It isn't a virtual call where the most derived version replaces the others.

```cpp
class [[ToastNode]] GAME_API Door : public toast::Node3D {
public:
	[[Reflect]] void open();    // runs first
};

class [[ToastNode]] GAME_API LockedDoor : public Door {
public:
	[[Reflect]] void open();    // runs second, after Door::open()
};
```

`lockedDoor.call("open")` runs `Door::open()`, then `LockedDoor::open()`, then `open` in each Lua script on the node,
if they define one. With a return value, you get the most derived C++ result; script results are dropped. So if
`LockedDoor` wants to *stop* the door opening, it can't do that by declaring its own `open()`: give the base a
check to call instead, like a reflected `canOpen()` the base asks before it does anything.

Within one type, only the first declaration with the name counts, so overloads don't work through reflection.
`FunctionInfo::callDynamic()` on a single `FunctionInfo` is the exception: it calls just that one method.

Members of type `signals::Signal<...>` are picked up as signals without any marker. They appear in the inspector's
signal list, and Lua can `connect`, `disconnect` and `fire` them. @ref manual_signals covers connecting them.

## What the generator gives you

For each node type the generator writes a `<name>.generated.hpp` with a `toast::Reflect<T>` specialization, and one
`reflect.generated.cpp` per module that registers everything when the module loads. It also writes `reflect.json`,
which the editor reads to build its inspector without loading your code, and `types.d.lua`, the LuaLS stubs that give
scripts autocomplete for your types. You never edit any of it. The `toast.reflect` xmake rule regenerates it before
each build, and files whose contents didn't change aren't touched, so an unrelated header edit doesn't rebuild every
generated file.

At run time all of it is a `toast::NodeInfo` per type:

```cpp
const toast::NodeInfo* info = toast::NodeRegistry::reflect("game::Vehicle");
if (info != nullptr && info->isA(toast::nodeTypeInfo<toast::Node3D>())) {
	if (const toast::FieldInfo* mass = info->getField("mass")) {
		mass->set(&*car, std::any {1500.0F});
	}
	info->call(&*car, "resetToSpawn");
}
```

`NodeRegistry::reflect()` takes the full name with its namespace, and follows aliases registered with
`registerAlias()` for renamed types. `nodeTypeInfo<T>()` gets the same pointer at compile time. `getField()`,
`getMethod()`, `getSignal()` and `getGroup()` search the type and then its bases. `isA()` walks the base chain, which
is what `Box::as<T>()` and `reflect_cast<T>()` use instead of `dynamic_cast`, because it works across extension
boundaries.

You'll mostly use the convenience wrappers on `Node` instead: `node.get<f32>("mass")`, `node.set("mass", 1500.0F)` and
`node.call("resetToSpawn")`. They also reach script variables and script functions with the same name, and `set()`
calls `onReflectedFieldChanged()` afterwards so the node can rebuild whatever depends on the field.

`onReflectedFieldChanged(name)` runs after `set()`, after an inspector edit and after an asset handle is rebound by
hot reload. It doesn't run for a plain C++ assignment, which is the point: inside your own class you assign members
directly and rebuild when you know you need to. An edit in the inspector takes this path:

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant Insp as Inspector (C#)
  participant WS as editor workspace (main thread)
  participant FI as FieldInfo
  participant N as your node
  Insp->>WS: NodeChangeParam(uid, "mass", "1500")
  Note over WS: next tick: parse the text into the field's type
  WS->>FI: set(node, std::any{1500.0F})
  FI->>N: mass = 1500.0F (private is fine)
  WS->>N: onReflectedFieldChanged("mass")
  WS-->>Insp: WorkspaceHistoryCommitted (undo step)
  WS-->>Insp: InspectorContent at 12 Hz: the stored value as text
</pre>@endhtmlonly

The inspector shows the value the node actually stored, not what you typed, so a value your setter rejected or a
`Range` clamped shows up corrected a moment later. @ref arch_ffi has the transport details.

Everything else on `NodeInfo`:

| Member | What it gives you |
|---|---|
| `type` | The full name, `"game::Vehicle"`. |
| `base_type` | The parent's `NodeInfo`, or null for `toast::Node`. |
| `all_fields`, `fields`, `groups` | Every field this type declares, the ones in no group, and the groups (each with its subgroups). Bases not included. |
| `methods`, `signals` | Declared by this type only. |
| `functions.list` | Bit set of the lifecycle hooks this type defines (`toast::TickFunctionList`). |
| `construct`, `destroy` | Factory and deleter. `construct` is null for `Interface` types. |
| `getField()`, `getMethod()`, `getSignal()`, `getGroup()` | Look the name up here, then in each base. |
| `getSignal(type, name)` | The signal declared by one exact type, for when a base and a subclass reuse a name. |
| `forEachSignal(fn)`, `forEachBaseType(fn)` | Walk the chain: signals most derived first; types root first. |
| `isA(other)` | True if this type is `other` or derives from it. |
| `hasFunction(mask)` | True if this type or a base implements any hook in the mask. The World uses it to skip nodes with nothing to tick. |
| `call(obj, name, args...)` | Typed call down the chain, then scripts. See above. |
| `callAllDynamic(obj, name, args)` | Same chain with `std::any` arguments, no scripts. |
| `id()` | FNV-1a hash of `type`. Stable across runs and machines. |

A `FieldInfo` has `name`, `type` (the C++ type as text), `value_type` (how it's stored, a `toast::FieldType`),
`is_array`, `attributes` (the marker's options as JSON) and the type-erased `get` and `set`. `hasAttribute("Unit")`
and `getAttribute("Unit")` read the options, and `isNodeReference()` tells you whether it's a single `Box<T>`. A
`FunctionInfo` has its `parameters` (name, type text, default value as source text), its `return_type`, and the two
ways to call it. `NodeRegistry::forEachType()` walks every registered type sorted by name, on a copy, so the visitor
may register more.

\hood
Private members are reached without `friend` through the explicit-instantiation trick: an explicit template
instantiation may name private members, so the generated code instantiates `_detail::Robber<Tag, &Vehicle::mass>`,
whose static constructor stores the member pointer in `_detail::Accessor<Tag>::member` at startup. `FieldAccess` reads
it from there. Lifecycle functions go through the same trick into plain function pointers in `NodeInfo::functions`.

Values cross the type-erased boundary as `std::any`. Enums travel as `i64` or `u64` depending on the underlying type's
signedness. `Box<T>` fields travel as `Box<Node>` and are narrowed with `as<T>()` on the way in. Integer fields accept
any built-in integer type and convert it.
\endhood

## Renaming a type

A scene stores node types by name, so renaming a class (or moving it to another namespace) would orphan every node
of it in saved scenes. Register the old name as an alias when your extension loads:

```cpp
void init(toast::ExtensionContext&) override {
	toast::NodeRegistry::registerAlias("toast::Panel", "ui::Panel");
}
```

That's a real one: the UI extension moved its panels out of the `toast` namespace, and scenes saved before still load.
`NodeRegistry::reflect("toast::Panel")` now returns `ui::Panel`'s info. Aliases belong to the module that registered
them and go away when it unloads. They're followed one step only, so if you rename twice, point both old names at
the newest. Resave your scenes eventually; the alias is a bridge, not a migration.

## Rules that bite

A setter ignores a value of the wrong type without a message. `set("mass", 1500)` with an `int` on a float field does
nothing. Match the type exactly, or use the inspector and Lua paths, which convert for you.

`FunctionInfo::call<R>()` checks argument and return types and asserts on a mismatch in debug builds. In release it
logs a warning and calls anyway, which is undefined behavior. Prefer `callDynamic()` when the types come from data.

A type whose base lives in another extension can only register after that extension loads. Otherwise the log says
`<type> derives <base>, which no loaded module provides`, and the type has no base chain: no inherited fields, no
inherited lifecycle. List the extension as a dependency in your manifest and the load order takes care of it
(@ref manual_extensions).

Two node classes with the same name in different namespaces overwrite each other's generated header, because the file
is named after the class alone. Give them different names.

Two extensions registering the same type name is allowed and logs
`Node type <name> is registered by two modules, the last one wins`. It's almost always a copy-pasted class.

When an extension unloads, its types are unregistered last (unload step 500), after every owner that might hold their
instances is gone and their assets are evicted. A node never outlives its `NodeInfo`.

## Structs, assets and events

The same generator handles three more markers.

### Value structs for Lua

`struct [[ToastStruct]]` makes a plain struct cross into Lua as a table, by value, in both directions. This one is
from the dummy game:

```cpp
struct [[ToastStruct]] Score {
	i32 points = 0;
	f32 multiplier = 1.0F;
};
```

```lua
local s = dummy.double_score({ points = 3, multiplier = 1.5 })    -- s.points == 6
```

Every data member becomes a key; no `[[Reflect]]` needed on them. Keys missing from a Lua table, or set to nil, keep
the struct's default, so Lua can pass `{ points = 3 }` alone. A key of the wrong type raises a Lua error naming the
field. Going back to Lua, you always get a fresh table, so changing it doesn't change the C++ value. Reflected
methods can take and return the struct, which is the main reason to have one.

The struct has to be trivially copyable and default constructible, or the generated code fails to compile with
`[[ToastStruct]] types must be trivially copyable`. No `std::string` or `std::vector` members, then. Asset
importers use `[[ToastStruct]]` for their `ImportSettings`, which the editor turns into the import window's form.

### Asset types

`[[ToastAsset(...)]]` on an `assets::Asset` subclass registers a new asset type with its loaders and editor settings.
The generator finds its hooks (`load`, `reload`, `create`, `import`, `thumbnail`) by name, the same way it finds
lifecycle functions on nodes. See @ref manual_assets and @ref tutorial_asset_type.

### Events

Any struct deriving `event::Event<T>` is exposed to Lua as `Events.T`, and is sendable from Lua when every field maps
to a Lua type. No marker needed. See @ref manual_events.

Next: @ref manual_time

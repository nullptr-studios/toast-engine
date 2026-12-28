@page arch_reflection Reflection code generation, end to end

@tableofcontents

C++ can't list a class's fields at run time, and Toast Engine needs that constantly: the inspector shows them, prefabs save
them, Lua reads them, the editor's Add Node menu lists the types. So we generate the code that does it. You put
attributes on a class. A tool reads your headers before the compiler does and writes tables of function pointers
that the engine registers when your library loads.

@ref manual_reflection covers what attributes to write and @ref tools_reflection documents every flag of the tool.
This page follows one class through the whole chain, from the attribute to the editor reading its JSON. It also
explains the less obvious pieces of generated code.

@dot
digraph {
  rankdir=TB; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  hdr [label="src/dummy/dummy.hpp\nclass [[ToastNode]] Counter"];
  rule [label="xmake rule toast.reflect\n(before_build)"];
  gen [label="reflection_generator\n(C#, tree-sitter)"];
  ghpp [label="include/generated/<target>/\ncounter.generated.hpp"];
  gcpp [label="reflect.generated.cpp\nregisterModuleTypes()"];
  json [label="reflect/<target>/reflect.json"];
  lua [label="types.d.lua, events.d.lua"];
  dll [label="your extension .dll"];
  act [label="ExtensionManager::activate()\nentry->register_types()"];
  reg [label="NodeRegistry, Lua structs,\nasset type registry"];
  cache [label=".toast/cache/reflect/<id>.json\ntype_index.json"];
  ed [label="editor ReflectionDatabase.cs"];
  hdr -> rule -> gen;
  gen -> ghpp; gen -> gcpp; gen -> json; gen -> lua;
  ghpp -> dll [label="compiled in"]; gcpp -> dll [label="compiled in"];
  dll -> act -> reg;
  json -> cache [label="installed, then copied\nby writeReflection()"];
  cache -> ed;
}
@enddot

## Step 1: the attributes

The markers are standard C++11 attributes. The compiler skips attributes it doesn't know, so only the generator reads
them. The running example is `Counter` from
`tools/dummy_game/src/dummy/dummy.hpp`:

@code{.cpp}
class [[ToastNode, Icon("Timer")]] DUMMY_API Counter : public toast::Node {
public:
	[[Reflect]] i32 ticks = 0;
	[[Reflect]] f32 speed = 1.0F;
	void tick();
	[[Reflect]] auto score() const -> Score;
};
@endcode

Four kinds of thing get picked up: classes with `[[ToastNode]]` (a `class`, not a `struct`), structs with
`[[ToastStruct]]`, classes with `[[ToastAsset(...)]]`, and any `struct X : Event<X>`. Inside a node:

- fields and methods need `[[Reflect]]`;
- lifecycle functions (`tick`, `init`, `begin` and the rest) are found by name;
- a member whose type contains `Signal<` is a signal without needing an attribute.

Access levels don't matter. `Counter` happens to make everything public, but a private field or hook is reflected the
same way.

## Step 2: the xmake rule runs the generator

Every extension target gets the `toast.reflect` rule through `toast.extension`. In `before_build` it runs:

```
reflection_generator
  --database   build/.../reflect/<target>/reflect.json
  --output     build/.../include/generated/<target>
  --include-root <xmake.lua dir>/src
  --register-fn registerModuleTypes
  --module     <manifest id>
  --namespace  <manifest namespace>
  --api-macro  <NS>_API
  --lua-stubs  .../types.d.lua
  --event-lua-stubs .../events.d.lua
  --lua-sources
  --input      src
```

The generator comes from the `reflection_generator` target when it's in the same xmake project (engine builds), or
from the SDK otherwise. `TOAST_SDK` wins over a cached `--toast_sdk`, because the editor sets the variable when it
builds a project. Missing both stops the build with
`<target>: set --toast_sdk=<engine sdk> (or TOAST_SDK) to find the reflection generator`.

Every file the generator writes goes through `OutputFile.WriteIfChanged`: UTF-8 without BOM with LF line endings. The
file isn't touched if the content is identical. That keeps an unrelated header edit from recompiling every generated
file.

## Step 3: inside the generator

The tool is C# (`tools/reflection_generator`) and single-threaded. `Pipeline.Run()` does this:

\htmlonly<pre class="mermaid">
flowchart TD
  A["HeaderFinder: *.hpp under each --input,<br/>only files containing ToastNode, Event&lt;,<br/>ToastStruct or ToastAsset"] --> B["per header: ExportMacros.Strip<br/>(removes XYZ_API and __declspec)"]
  B --> C["tree-sitter C++ parse"]
  C --> D["NodeParser + Validation"]
  C --> E["EventParser"]
  C --> F["StructParser: structs, assets"]
  D --> G["nodes, events, structs, assets<br/>(header order, events deduplicated)"]
  E --> G
  F --> G
  G --> J["Database.Serialize: reflect.json<br/>(still header order)"]
  G --> H["InheritanceOrder.Sort<br/>(parents before children)"]
  H --> I["CppOutput: *.generated.hpp,<br/>reflect.generated.cpp"]
  H --> K["LuaOutput: types.d.lua, events.d.lua"]
</pre>\endhtmlonly

Stripping the export macros first matters because tree-sitter doesn't know `DUMMY_API` is a macro and would otherwise
misread the class head. The namespace a type lands in is the innermost `namespace` block only, so write
`namespace game::enemies {` rather than nesting two blocks.

Field types map to inspector kinds by name (`Rules/FieldKinds.cs`): `bool`, the integer spellings, `float`/`f32`,
`double`/`f64`, strings, `UID`/`Handle<>`/`Box<>` as UIDs, `vec2` to `vec4`, `quat`, and `std::vector<T>` as an array
of its element. Anything it doesn't recognize (enums and aliases included) becomes an int. It compiles, and you get
the wrong widget; use `Enum("A", "B")` on enum fields.

Validation errors stop the build. The two you can hit by accident are a reflected field named like one of the
engine's reserved members (`m_uid`, `m_name`, `m_local_enabled`, `m_parent`, `m_source_prefab`) and a group name
starting with `~`, which the prefab format reserves.

## Step 4: what the generated code looks like

This is `counter.generated.hpp`, shortened, exactly as the generator writes it for `Counter`:

@code{.cpp}
namespace toast {
namespace _detail {
	struct counter_ticks_tag { using type = i32 dummy::Counter::*; };
	template struct Robber<counter_ticks_tag, &dummy::Counter::ticks>;

	struct counter_tick_tag { using type = void (dummy::Counter::*)(); };
	template struct Robber<counter_tick_tag, &dummy::Counter::tick>;
	inline void counter_tick(void* obj) {
		(static_cast<dummy::Counter*>(obj)->*Accessor<counter_tick_tag>::member)();
	}

	inline dummy::Counter* counter_construct() { return new dummy::Counter(); }
	inline void counter_delete(dummy::Counter* obj) { delete obj; }
}

template<>
struct Reflect<dummy::Counter> {
	static constexpr std::string_view name = "dummy::Counter";

	inline static const std::array<FieldInfo, 2> _all_field_info = { {
		{ .name = "ticks", .type = "i32", .value_type = FieldType::int_t, /* ... */
		  .get = &FieldAccess<dummy::Counter, i32, _detail::counter_ticks_tag>::get,
		  .set = &FieldAccess<dummy::Counter, i32, _detail::counter_ticks_tag>::set },
		/* speed ... */
	} };

	static constexpr TickFunctions tick_functions = {
		.list = TickFunctionList::tick,
		.tick = &_detail::counter_tick,
	};

	inline static const toast::NodeInfo type_info = {
		.type = name, .base_type = nullptr, /* fields, signals, groups, methods */
		.functions = tick_functions,
		.construct = /* counter_construct */, .destroy = /* counter_delete */,
		.base_name = "toast::Node",
	};
};
}
@endcode

### Reaching private members without friends

The generated code takes the address of every reflected member through a `Robber`, whether the member is public or
not. Taking the address of a private member from outside the class is legal because of one rule in
the standard: access checking doesn't apply to the template arguments of an *explicit instantiation*. So
`template struct Robber<counter_ticks_tag, &dummy::Counter::ticks>;` may name a private member. `Robber`'s static
instance has a constructor that copies the pointer into `Accessor<Tag>::member` during static initialization, and from
then on `FieldAccess` reads it from there. The class needs no `friend` declarations and no macros inside its body.

### Lifecycle hooks without a vtable

`tick_functions` holds one plain function pointer per hook the class itself declares, plus a bit set saying which.
`Node::callTickNative()` recurses down `NodeInfo::base_type` and calls each level's pointer, base first, so a class
and its base can both have a `tick()` and both run, and neither is virtual. A node whose classes declare no per-frame
hook at all never enters the tick schedule. Hooks are called with no arguments, which is why `void tick(f64)` doesn't
compile.

### Methods, two ways

Each `[[Reflect]]` method gets a typed invoker for C++ callers (`FunctionInfo::call<R>(obj, args...)`, which checks the
decayed argument and return `type_info`s) and a dynamic one taking `std::span<const std::any>` for Lua, signals and
the editor's buttons. Overloads aren't supported: the first declaration wins, silently.

### The registration function

`reflect.generated.cpp` defines `nodeTypeInfo<T>()` with explicit instantiations exported through your API macro,
struct field tables for `[[ToastStruct]]`s, and `registerModuleTypes()`:

@code{.cpp}
void registerModuleTypes() {
	static const std::array<const NodeInfo*, 3> all_types = { {
		&Reflect<dummy::Shape>::type_info,
		&Reflect<dummy::Square>::type_info,
		&Reflect<dummy::Counter>::type_info,
	} };
	for (const auto* info : all_types) {
		NodeRegistry::registerNode(info);
	}
	toast::lua::_detail::registerStruct<dummy::Score>("dummy::Score", k_struct_0_fields);
	{
		// [[ToastAsset]] dummy::Note
		::assets::AssetTypeInfo info { .type = "note", .cpp_type = "dummy::Note", /* ... */ };
		info.load_raw = [](std::vector<u8> bytes) -> std::unique_ptr<::assets::Asset> { return T::load(std::move(bytes)); };
		/* reload_in_place, create, import with ImportSettings read from JSON by field name */
		::assets::setHandleType<T>(info);
		::assets::registerType(info);
	}
	TOAST_TRACE("Reflection", "Registered 3 nodes, 2 structs and 1 assets (registerModuleTypes)");
}
@endcode

Types are listed parents first, so a derived class registered in the same module always finds its base.

## Step 5: registration at load

`TOAST_EXTENSION(Type)` puts `&toast::registerModuleTypes` into the `ExtensionEntry` the engine reads. If your target
doesn't use the `toast.extension` rule, nothing generates that function and you get a link error naming it.

`ExtensionManager::activate()` calls `register_types()` inside the extension's `ModuleScope`, before `create()` and
`init()`, so every registration is tagged with the extension's module and `init()` can already create its own nodes.
For each node type, `NodeRegistry::registerNode()` strips a leading `::`, then links `base_type` by looking up
`base_name`. A base that lives in another module has to be registered already, which the load order guarantees for
anything you depend on; otherwise it logs an error. Registering a name another module already registered warns
"registered by two modules, the last one wins". `registerAlias(old, new)` keeps prefabs working after a rename.

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant EM as ExtensionManager::activate()
  participant MS as ModuleScope(id)
  participant RF as registerModuleTypes()
  participant NR as NodeRegistry
  participant LS as Lua structs
  participant AT as asset type registry
  EM->>MS: enter (currentModule() = id)
  EM->>RF: entry->register_types()
  loop every node, parents first
    RF->>NR: registerNode(&Reflect#lt;T#gt;::type_info)
    NR->>NR: base_type null? look up base_name
    NR-->>NR: TOAST_ERROR "X derives Y, which no loaded module provides"
    NR->>NR: insert_or_assign(name, {info, id})
  end
  RF->>LS: registerStruct#lt;T#gt;(name, fields)
  RF->>AT: setHandleType#lt;T#gt;, registerType(info)
  RF-->>EM: TOAST_TRACE "Registered N nodes, ..."
  EM->>MS: leave
  Note over EM: then create(), init(), writeReflection()
</pre>\endhtmlonly

The first `registerNode` or `registerAlias` call also hooks the "node types"
unload step at 500, once per process. That's where the module's entries are
erased again.

The engine's own types go through the same machinery: its function is `registerEngineTypes()`, called first thing in
`Engine::init()` so extensions can derive from `toast::Node` and `toast::Node3D`.

When the module unloads, node types are removed at unload step 500. Asset types go at 310, Lua structs at 24 (see
@ref arch_modules).

## Step 6: the editor's copy

`reflect.json` describes the module for tools: `{id, namespace}`, then every node with its fields, attributes, methods
and signals, every event, struct or asset type. Keys are snake_case and type text is under `typename`. The
extension's install step copies it next to the library, and `activate()` copies it to
`.toast/cache/reflect/<id>.json`. It also updates `type_index.json`, a map from qualified node type to extension name,
dropping the extension's old entries first so a renamed type stops pointing at it. Entries of extensions that are no
longer in the project are kept on purpose: when a scene contains a node type nothing provides, the engine looks it up
there and can say which extension is missing ("N node(s) could not be loaded because they require X (Type)").

The `<id>.json` files get no such grace. In the editor, every reload, removal or switch-off ends with
`pruneReflection()`, which deletes the file of any extension that isn't active, so its types leave the node picker with
it.

The editor's `ReflectionDatabase.Update()` reads every file in that folder (skipping the index) after each reload and
builds its node tree, its inspector descriptions, its asset type list. That's why the editor knows your fields without loading
any C++ itself, and why renaming a property in the generator's DTOs breaks the editor.

## Where to start reading the code

| To understand | Open |
|---|---|
| The whole generator run, in order | `tools/reflection_generator/Pipeline.cs` |
| Which headers get parsed | `tools/reflection_generator/Parsing/HeaderFinder.cs`, `Parsing/ExportMacros.cs` |
| How a class head and its members are read | `tools/reflection_generator/Parsing/NodeParser.cs`, `Parsing/AttributeReader.cs` |
| Type text to inspector kind | `tools/reflection_generator/Rules/FieldKinds.cs` |
| Which types Lua understands, for events and stubs | `tools/reflection_generator/Rules/LuaTypes.cs` |
| Groups, subgroups and the inspector order | `tools/reflection_generator/Analysis/FieldLayout.cs` |
| Every decision the templates don't make (accessors, invokers) | `tools/reflection_generator/Output/CppViews.cs` |
| The generated C++ itself | `tools/reflection_generator/Output/Templates/*.scriban` |
| The `reflect.json` schema | `tools/reflection_generator/Output/Database.cs` |
| `Robber`, `Accessor`, `FieldAccess`, `EnumFieldAccess` | `engine/src/toast/reflect/reflect.hpp` |
| `NodeInfo`, `registerNode`, base linking, aliases | `engine/src/toast/reflect/reflect_node.hpp`, `reflect_node.cpp` |
| The rule that runs it all | `xmake/rules/reflect.lua` |
| Copying `reflect.json` into the project cache | `ExtensionManager::writeReflection()` in `engine/src/toast/extensions/extension_manager.cpp` |
| The editor's side | `toast-editor/app/Engine/ReflectionDatabase.cs` |

## Rough edges

- Two node classes with the same name in different namespaces write the same `<slug>.generated.hpp` and overwrite each
  other. Keep class names unique per module.
- `[[ToastNode]]` on a `struct` is ignored.
- A templated base class isn't recognized as the parent.
- A few headers in the codebase use `Units(...)`; the editor reads `Unit(...)`.
- Don't run `dotnet build` inside `tools/reflection_generator`. The `obj/` and `bin/` folders it leaves break the xmake
  build of the tool with duplicate attributes.

Next: @ref arch_ffi

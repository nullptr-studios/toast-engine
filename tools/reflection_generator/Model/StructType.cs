/**
 * @file StructType.cs
 * @author Xein
 * @date 27 Nov 2026
 * @brief `[[ToastStruct]]` value types and `[[ToastAsset(...)]]` asset classes as parsed from headers
 * @ingroup tool_reflect
 */

namespace ReflectionGenerator.Model;

/**
 * @brief A plain struct Lua can pass by value, marked `struct [[ToastStruct]] Score { ... };`
 *
 * Every non-static data member is exposed, `[[Reflect]]` or not. Methods,
 * static members and nested types are skipped.
 *
 * @param Name        Struct name
 * @param Namespace   Every enclosing namespace and class joined with `::` (`dummy::Note` for a nested `ImportSettings`), or null
 * @param Attributes  Struct attributes with `ToastStruct` removed
 * @param Fields      Data members in declaration order
 * @param SourceFile  Include path of the header
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record StructType(
	string Name,
	string? Namespace,
	AttributeList Attributes,
	IReadOnlyList<Field> Fields,
	string SourceFile)
{
	// Name the struct is registered under in Lua and in reflect.json.
	public string QualifiedName => Strings.Qualify(Namespace, Name);

	// Doc comment and position, for the Lua stubs.
	public Origin Origin { get; init; } = Origin.None;
}

/**
 * @brief An asset type declared with `[[ToastAsset(Extension(".tnote"), Name("Note"), ...)]]`
 *
 * The options inside `ToastAsset(...)` are flattened into Attributes, so
 * `Loader(toml)` reads like any other attribute. Which hooks the class has
 * is read from its member function names, not from attributes.
 *
 * @param Name            Class name
 * @param Namespace       Innermost enclosing namespace, or null
 * @param Attributes      Class attributes and the `ToastAsset` options
 * @param Members         Which of load/reload/create/import/thumbnail the class declares
 * @param ImportSettings  The nested `ImportSettings` struct, or null when the type has no importer settings
 * @param SourceFile      Include path of the header
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record AssetType(
	string Name,
	string? Namespace,
	AttributeList Attributes,
	AssetMembers Members,
	StructType? ImportSettings,
	string SourceFile)
{
	// C++ name used in the generated registration.
	public string QualifiedName => Strings.Qualify(Namespace, Name);

	// Asset type id: `Type("...")` or the snake_case class name (`MaterialInstance` becomes `material_instance`).
	public string TypeId => Attributes.FirstArg("Type") ?? Strings.SnakeCase(Name);

	// Name of the type in Lua: `LuaName("...")` or the class name.
	public string LuaName => Attributes.FirstArg("LuaName") ?? Name;

	// `assets::Loader` enumerator: `raw` (default), `toml` or `schema_toml`. It picks which `load()` signature the generated code calls.
	public string Loader => Attributes.FirstArg("Loader") ?? "raw";

	// `assets::Reload` enumerator: `Reload(...)` if given, else `in_place` when the class has `reload()` and `replace` otherwise.
	public string Reload => Attributes.FirstArg("Reload") ?? (Members.Reload ? "in_place" : "replace");
}

/**
 * @brief Which asset hooks a class declares, found by function name anywhere in its body
 * @param Load       Has `load`; required in practice: the generated code always calls it
 * @param Reload     Has `reload(std::vector<u8>)` for in-place hot reload
 * @param Create     Has `create()`, which makes the type creatable from the editor
 * @param Import     Has `import(ImportContext&, const ImportSettings&)`
 * @param Thumbnail  Has `thumbnail(ThumbnailContext&)`
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record AssetMembers(bool Load, bool Reload, bool Create, bool Import, bool Thumbnail);

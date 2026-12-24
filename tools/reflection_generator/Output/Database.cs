/**
 * @file Database.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Writes `reflect.json`, the module's type database for the editor
 * @ingroup tool_reflect
 */

using System.Text.Encodings.Web;
using System.Text.Json;
using System.Text.Json.Serialization;
using ReflectionGenerator.Analysis;
using ReflectionGenerator.Model;
using ReflectionGenerator.Rules;

namespace ReflectionGenerator.Output;

// keys must stay in step with editor/Engine/ReflectionDatabase.cs
/**
 * @brief JSON writer for `reflect.json`
 *
 * Property names are snake_case (`source_file`, `global_fields`), except
 * `typename` on fields, signals and event fields. The shape, trimmed:
 * @code{.json}
 * {
 *   "module": { "id": "com.toast.dummy", "namespace": "dummy" },
 *   "nodes": [ { "name": "Counter", "namespace": "dummy", "parent": { "name": "Node", "namespace": "toast" },
 *                "fields": [ ... ], "groups": [ ... ], "tick_functions": { "tick": true, ... } } ],
 *   "events": [ ... ], "structs": [ ... ], "assets": [ ... ]
 * }
 * @endcode
 *
 * The editor (and its ReflectionDatabase) reads these keys, so renaming a
 * DTO property is a breaking change for it.
 *
 * @ingroup tool_reflect
 */
internal static class Database
{
	private static readonly JsonSerializerOptions JsonOptions = new() {
		WriteIndented = true,
		PropertyNamingPolicy = JsonNamingPolicy.SnakeCaseLower,
		Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
	};

	/**
	 * @brief Builds the whole database document
	 * @param module   Module id (`--module`), e.g. `engine` or the extension id
	 * @param ns       Module namespace (`--namespace`)
	 * @param nodes    Nodes, parents first
	 * @param events   Every event, supported or not
	 * @param structs  Lua value structs
	 * @param assets   Asset types
	 * @return The JSON text with LF line endings
	 */
	public static string Serialize(
		string module, string ns, IEnumerable<NodeType> nodes, IEnumerable<EventType> events, IEnumerable<StructType> structs,
		IEnumerable<AssetType> assets) =>
		ToJson(new DatabaseDto(
			new ModuleDto(module, ns),
			nodes.Select(NodeDto.From).ToList(),
			events.Select(EventDto.From).ToList(),
			structs.Select(StructDto.From).ToList(),
			assets.Select(AssetDto.From).ToList()));

	/**
	 * @brief Serializes just a node array, nothing in the generator calls it today
	 * @param nodes  Nodes to write
	 * @return The JSON array text
	 */
	public static string SerializeNodes(IEnumerable<NodeType> nodes) =>
		ToJson(nodes.Select(NodeDto.From).ToList());

	/**
	 * @brief Serializes with JsonOptions and normalizes line endings to LF
	 * @param value  DTO to write
	 * @return The JSON text
	 */
	private static string ToJson(object value) => JsonSerializer.Serialize(value, JsonOptions).Replace("\r\n", "\n");

	/**
	 * @brief Root object of `reflect.json`
	 * @param Module   Module id and namespace
	 * @param Nodes    Node entries
	 * @param Events   Event entries
	 * @param Structs  Struct entries
	 * @param Assets   Asset type entries
	 * @return An immutable record compared by value
	 */
	private sealed record DatabaseDto(ModuleDto Module, List<NodeDto> Nodes, List<EventDto> Events, List<StructDto> Structs, List<AssetDto> Assets);

	/**
	 * @brief The `module` object
	 * @param Id         Module id
	 * @param Namespace  C++ and Lua namespace of the module
	 * @return An immutable record compared by value
	 */
	private sealed record ModuleDto(string Id, string Namespace);

	/**
	 * @brief A `structs` entry
	 * @param Name        Struct name
	 * @param Namespace   Full enclosing scope, or null
	 * @param Attributes  Attributes by name
	 * @param Fields      Data members
	 * @param SourceFile  Header include path
	 * @return An immutable record compared by value
	 */
	private sealed record StructDto(string Name, string? Namespace, SortedDictionary<string, string[]> Attributes, List<FieldDto> Fields, string SourceFile)
	{
		// Plain comments in record bodies: Doxygen folds doc comments here into the record's docs.
		// Converts a parsed struct.
		public static StructDto From(StructType s) =>
			new(s.Name, s.Namespace, s.Attributes.ByName(), s.Fields.Select(FieldDto.From).ToList(), s.SourceFile);
	}

	/**
	 * @brief An `assets` entry: everything the editor needs to show, create and import the type
	 * @param Type            Type id, e.g. `note`
	 * @param Name            C++ class name
	 * @param Namespace       Innermost namespace, or null
	 * @param LuaName         Name in Lua
	 * @param DisplayName     `Name("...")` or the class name
	 * @param Extensions      Every `Extension(...)` argument
	 * @param Sources         Every `Sources(...)` argument: source file extensions the importer takes
	 * @param Outputs         Every `Outputs(...)` argument, or just the type id
	 * @param Icon            `Icon(...)` or null
	 * @param Color           `Color(...)` or null
	 * @param Chip            `Chip(...)` or null
	 * @param Category        `Category(...)` or null
	 * @param Editor          `Editor(...)`, else `schema` for `schema_toml` loaders and `generic` otherwise
	 * @param Schema          `Schema(...)` or null
	 * @param Loader          Loader enumerator name
	 * @param Reload          Reload enumerator name
	 * @param Creatable       Has `create()` or the `Creatable` attribute
	 * @param Editable        False with the `ReadOnly` attribute
	 * @param HasThumbnail    Declares `thumbnail()`
	 * @param HasImporter     Declares `import()`
	 * @param ImportSettings  Fields of the nested ImportSettings
	 * @param Attributes      Every attribute by name
	 * @param SourceFile      Header include path
	 * @return An immutable record compared by value
	 */
	private sealed record AssetDto(
		string Type,
		string Name,
		string? Namespace,
		string LuaName,
		string DisplayName,
		List<string> Extensions,
		List<string> Sources,
		List<string> Outputs,
		string? Icon,
		string? Color,
		string? Chip,
		string? Category,
		string Editor,
		string? Schema,
		string Loader,
		string Reload,
		bool Creatable,
		bool Editable,
		bool HasThumbnail,
		bool HasImporter,
		List<FieldDto> ImportSettings,
		SortedDictionary<string, string[]> Attributes,
		string SourceFile)
	{
		// Converts a parsed asset type, applying the defaults listed on the record.
		public static AssetDto From(AssetType a)
		{
			var attrs = a.Attributes;
			// Options that may repeat (Extension, Sources, Outputs) are flattened
			// across every occurrence, so `Extension(".a"), Extension(".b")` and
			// `Extension(".a", ".b")` mean the same thing.
			List<string> All(string name) => attrs.Where(x => x.Name == name).SelectMany(x => x.Args).ToList();
			return new AssetDto(
				a.TypeId,
				a.Name,
				a.Namespace,
				a.LuaName,
				attrs.FirstArg("Name") ?? a.Name,
				All("Extension"),
				All("Sources"),
				All("Outputs").Count > 0 ? All("Outputs") : [a.TypeId],
				attrs.FirstArg("Icon"),
				attrs.FirstArg("Color"),
				attrs.FirstArg("Chip"),
				attrs.FirstArg("Category"),
				attrs.FirstArg("Editor") ?? (a.Loader == "schema_toml" ? "schema" : "generic"),
				attrs.FirstArg("Schema"),
				a.Loader,
				a.Reload,
				a.Members.Create || attrs.Has("Creatable"),
				!attrs.Has("ReadOnly"),
				a.Members.Thumbnail,
				a.Members.Import,
				a.ImportSettings?.Fields.Select(FieldDto.From).ToList() ?? [],
				attrs.ByName(),
				a.SourceFile);
		}
	}

	/**
	 * @brief A node's `parent` object
	 * @param Name       Parent class name as written
	 * @param Namespace  Its namespace if it was qualified, else null
	 * @return An immutable record compared by value
	 */
	private sealed record ParentDto(string Name, string? Namespace);

	/**
	 * @brief One attribute in a signal's `attrs_list`, kept in source order
	 * @param Name  Attribute name
	 * @param Args  Its arguments
	 * @return An immutable record compared by value
	 */
	private sealed record AttributeDto(string Name, List<string> Args);

	/**
	 * @brief A method parameter
	 * @param Name     Parameter name
	 * @param Type     C++ type text
	 * @param Default  Default value text, or null
	 * @return An immutable record compared by value
	 */
	private sealed record ParameterDto(string Name, string Type, string? Default);

	/**
	 * @brief A field of a node, struct or import settings
	 * @param Name        Member name
	 * @param TypeName    C++ type text, written as `typename`
	 * @param FieldType   FieldKind name
	 * @param IsArray     Whether it's a `std::vector`
	 * @param Attributes  Attributes by name
	 * @param Default     Initializer text, or null
	 * @return An immutable record compared by value
	 */
	private sealed record FieldDto(
		string Name,
		[property: JsonPropertyName("typename")] string TypeName,
		string FieldType,
		bool IsArray,
		SortedDictionary<string, string[]> Attributes,
		string? Default)
	{
		// Converts a parsed field.
		public static FieldDto From(Field f) =>
			new(f.Name, f.TypeName, f.Kind.Name(), f.IsArray, f.Attributes.ByName(), f.Default);
	}

	/**
	 * @brief A reflected method
	 * @param Name        Method name
	 * @param ReturnType  C++ return type
	 * @param Parameters  Its parameters
	 * @param Attributes  Attributes by name (`Button`, `EditorAction`...)
	 * @param IsConst     Whether it's a const member function
	 * @return An immutable record compared by value
	 */
	private sealed record MethodDto(
		string Name,
		string ReturnType,
		List<ParameterDto> Parameters,
		SortedDictionary<string, string[]> Attributes,
		bool IsConst)
	{
		// Converts a parsed method.
		public static MethodDto From(Method m) => new(
			m.Name,
			m.ReturnType,
			m.Parameters.Select(p => new ParameterDto(p.Name, p.Type, p.Default)).ToList(),
			m.Attributes.ByName(),
			m.IsConst);
	}

	/**
	 * @brief A signal member
	 * @param Name        Member name
	 * @param TypeName    Full signal type, written as `typename`
	 * @param Arguments   Template arguments
	 * @param AttrsList   Attributes in source order, duplicates kept
	 * @param Attributes  Attributes by name
	 * @return An immutable record compared by value
	 */
	private sealed record SignalDto(
		string Name,
		[property: JsonPropertyName("typename")] string TypeName,
		List<string> Arguments,
		List<AttributeDto> AttrsList,
		SortedDictionary<string, string[]> Attributes)
	{
		// Converts a parsed signal.
		public static SignalDto From(Signal s) => new(
			s.Name,
			s.TypeName,
			s.Arguments.ToList(),
			s.Attributes.Select(a => new AttributeDto(a.Name, a.Args.ToList())).ToList(),
			s.Attributes.ByName());
	}

	/**
	 * @brief A subgroup inside a group
	 * @param Name    Subgroup name
	 * @param Fields  Its fields
	 * @return An immutable record compared by value
	 */
	private sealed record SubgroupDto(string Name, List<FieldDto> Fields);

	/**
	 * @brief An inspector group
	 * @param Name       Group name
	 * @param Subgroups  Its subgroups
	 * @param Fields     Fields directly in the group
	 * @return An immutable record compared by value
	 */
	private sealed record GroupDto(string Name, List<SubgroupDto> Subgroups, List<FieldDto> Fields);

	/**
	 * @brief A `nodes` entry
	 * @param Name           Class name
	 * @param Namespace      Innermost namespace, or null
	 * @param Parent         First base class, or null
	 * @param Attributes     Class attributes by name (`Icon`, `Hidden`...)
	 * @param Functions      Declared lifecycle method names
	 * @param Methods        Reflected methods
	 * @param Fields         Every reflected field in declaration order
	 * @param Signals        Signals
	 * @param SourceFile     Header include path
	 * @param Groups         Grouped fields
	 * @param GlobalFields   Fields outside any group
	 * @param TickFunctions  Every lifecycle flag mapped to whether the node declares it
	 * @param IsInterface    `Interface` attribute
	 * @return An immutable record compared by value
	 */
	private sealed record NodeDto(
		string Name,
		string? Namespace,
		ParentDto? Parent,
		SortedDictionary<string, string[]> Attributes,
		List<string> Functions,
		List<MethodDto> Methods,
		List<FieldDto> Fields,
		List<SignalDto> Signals,
		string SourceFile,
		List<GroupDto> Groups,
		List<FieldDto> GlobalFields,
		Dictionary<string, bool> TickFunctions,
		bool IsInterface)
	{
		// Converts a parsed node. Fields appear twice on purpose: flat in
		// `fields` and arranged in `groups` / `global_fields`.
		public static NodeDto From(NodeType node)
		{
			var layout = FieldLayout.From(node.Fields);
			return new NodeDto(
				node.Name,
				node.Namespace,
				node.Parent is { } p ? new ParentDto(p.Name, p.Namespace) : null,
				node.Attributes.ByName(),
				node.TickFunctions.ToList(),
				node.Methods.Select(MethodDto.From).ToList(),
				node.Fields.Select(FieldDto.From).ToList(),
				node.Signals.Select(SignalDto.From).ToList(),
				node.SourceFile,
				layout.Groups.Select(g => new GroupDto(
					g.Name,
					g.Subgroups.Select(s => new SubgroupDto(s.Name, s.Fields.Select(FieldDto.From).ToList())).ToList(),
					g.Fields.Select(FieldDto.From).ToList())).ToList(),
				layout.GlobalFields.Select(FieldDto.From).ToList(),
				Rules.TickFunctions.All.ToDictionary(t => t.Flag, t => node.TickFunctions.Contains(t.Method)),
				node.IsInterface);
		}
	}

	/**
	 * @brief An event field
	 * @param Name      Field name
	 * @param TypeName  C++ type, written as `typename`
	 * @param LuaType   Lua type, or null when Lua can't represent it
	 * @param Readable  Whether Lua can read it
	 * @return An immutable record compared by value
	 */
	private sealed record EventFieldDto(
		string Name,
		[property: JsonPropertyName("typename")] string TypeName,
		string? LuaType,
		bool Readable);

	/**
	 * @brief An `events` entry, written for unsupported events too
	 * @param Name                   Event name
	 * @param Namespace              Innermost namespace, or null
	 * @param Fields                 Public fields
	 * @param SourceFile             Header include path
	 * @param ConstructorCompatible  Whether Lua can construct it
	 * @param Supported              Whether every field has a Lua type
	 * @param Sendable               Whether Lua may send it
	 * @param SkipReason             Why it isn't supported, or null
	 * @return An immutable record compared by value
	 */
	private sealed record EventDto(
		string Name,
		string? Namespace,
		List<EventFieldDto> Fields,
		string SourceFile,
		bool ConstructorCompatible,
		bool Supported,
		bool Sendable,
		string? SkipReason)
	{
		// Converts a parsed event.
		public static EventDto From(EventType e) => new(
			e.Name,
			e.Namespace,
			e.Fields.Select(f => new EventFieldDto(f.Name, f.TypeName, f.LuaType, f.Readable)).ToList(),
			e.SourceFile,
			e.ConstructorCompatible,
			e.Supported,
			e.Sendable,
			e.SkipReason);
	}
}

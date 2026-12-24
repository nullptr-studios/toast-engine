/**
 * @file LuaTypes.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Every C++ to Lua type mapping the generator makes, for the LuaLS stubs and the event checks
 * @ingroup tool_reflect
 */

using ReflectionGenerator.Model;

namespace ReflectionGenerator.Rules;

// every c++ to lua type decision lives here with one function per place a type shows up
/**
 * @brief C++ to Lua type names, one function per place a type appears
 *
 * The names are LuaLS annotation types (`integer`, `vec3`, `Signal2<...>`)
 * that match the classes declared in the engine's own Lua stubs. They only
 * drive editor completion and the event support check; the runtime binding
 * doesn't read them.
 *
 * @ingroup tool_reflect
 * @see @ref scripting_overview
 */
internal static class LuaTypes
{
	private static HashSet<string> s_structs = [];

	/**
	 * @brief Tells the type mapping which names are `[[ToastStruct]]` types, before any stub is rendered
	 * @param names  Struct names without namespace
	 */
	public static void SetStructs(IEnumerable<string> names) => s_structs = names.ToHashSet(StringComparer.Ordinal);

	/**
	 * @brief The struct class a C++ type names, if it's a known `[[ToastStruct]]`
	 * @param cpp  C++ type text, possibly qualified, `const` or a reference
	 * @return The bare struct name, or null
	 */
	private static string? StructName(string cpp)
	{
		var bare = cpp.Replace("const", "").Replace("&", "").Replace("*", "").Trim().Bare();
		return s_structs.Contains(bare) ? bare : null;
	}

	/**
	 * @brief Lua type of a `[[ToastStruct]]` data member, which isn't limited to the reflected field kinds
	 * @param field  The member
	 * @return A LuaLS type name
	 */
	public static string ForStructField(Field field)
	{
		var type = ForField(field);
		return type is "any" or "any[]" ? ForCppType(field.TypeName) : type;
	}

	/**
	 * @brief Lua type of a reflected node field
	 *
	 * `vec3`/`vec4` with the `Color` attribute become `color3`/`color4`.
	 * Handles become the asset type's bare name, boxes the node's bare name.
	 * Arrays get `[]`.
	 *
	 * @param field  The field
	 * @return A LuaLS type name
	 */
	public static string ForField(Field field)
	{
		var color = field.Attributes.Has("Color");
		var type = field.Kind switch {
			FieldKind.Bool => "boolean",
			FieldKind.Int => "integer",
			FieldKind.Float or FieldKind.Double => "number",
			FieldKind.String => "string",
			FieldKind.Vec2 => "vec2",
			FieldKind.Vec3 => color ? "color3" : "vec3",
			FieldKind.Vec4 => color ? "color4" : "vec4",
			FieldKind.Quaternion => "quat",
			FieldKind.Uid => ForHandleOrBox(field.TypeName),
			_ => StructName(field.TypeName.TrimStartText("std::vector<").TrimEnd('>')) ?? "any",
		};
		return field.IsArray ? type + "[]" : type;
	}

	/**
	 * @brief Lua type of a Uid-kind field: `Box<T>` gives `T`, `Handle<T>` gives `T`, a raw UID gives `any`
	 * @param typeName  Field type, possibly wrapped in `std::vector<...>`
	 * @return The element's Lua type (no `[]`)
	 */
	private static string ForHandleOrBox(string typeName)
	{
		// `toast::Box<Enemy>` is as common as `Box<Enemy>`
		var inner = typeName.TrimStartText("std::vector<").TrimEnd('>').TrimStartText("toast::");
		if (inner.StartsWith("Box<", StringComparison.Ordinal)) {
			return inner["Box<".Length..].TrimEnd('>').Bare();
		}
		return inner.Contains("Handle<") ? ForHandle(inner) : "any";
	}

	// asset handles need the same type names as runtime markers
	/**
	 * @brief Asset type name inside `Handle<...>`, without its namespace
	 * @param type  Text containing `Handle<`
	 * @return `Texture` for `assets::Handle<assets::Texture>`, or `Asset` if nothing follows the bracket
	 */
	private static string ForHandle(string type)
	{
		var afterBracket = type[(type.IndexOf("Handle<", StringComparison.Ordinal) + "Handle<".Length)..].TrimStart();
		var name = new string(afterBracket.TakeWhile(c => char.IsLetterOrDigit(c) || c is '_' or ':').ToArray());
		return name.Length == 0 ? "Asset" : name.Bare();
	}

	// parameters, return values and signal arguments
	/**
	 * @brief Lua type of a parameter, return value or signal argument
	 *
	 * Unlike ForField() this works on substrings, checked in a fixed order,
	 * so it's forgiving but can be fooled: `std::string_view` is `string`,
	 * and a type named `Interval` matches `int` and comes out `integer`.
	 * `std::optional<T>` becomes `T|nil` and `std::vector<T>` becomes `T[]`.
	 *
	 * @param cpp  C++ type text
	 * @return A LuaLS type; `nil` for `void`, `any` when nothing matched
	 */
	public static string ForCppType(string cpp)
	{
		var type = cpp.Trim();

		if (Unwrap(type, "std::optional<") is { } optional) return ForCppType(optional) + "|nil";
		if (Unwrap(type, "std::vector<") is { } vector) return ForCppType(vector) + "[]";

		if (type.Contains("Box<")) {
			var inner = type.Split("Box<").ElementAtOrDefault(1) ?? "Node";
			return inner.TrimEnd('>', '&', ' ').Bare();
		}
		if (type.Contains("Handle<")) return ForHandle(type);
		// before the substring checks, so a struct named `Interval` isn't read as `int`
		if (StructName(type) is { } structName) return structName;
		if (type.Contains("bool")) return "boolean";
		if (type.Contains("float") || type.Contains("double") || IsAlias(type, "f32", "f64")) return "number";
		if (type.Contains("string")) return "string";
		if (type.Contains("vec4")) return "vec4";
		if (type.Contains("vec3")) return "vec3";
		if (type.Contains("vec2")) return "vec2";
		if (type.Contains("quat")) return "quat";
		if (type == "void") return "nil";
		if (type.Contains("int") || type.Contains("long") || type.Contains("short") || type == "char") return "integer";
		if (IsAlias(type, "i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "isize", "usize")) return "integer";
		return "any";
	}

	/**
	 * @brief Tells whether a type is exactly one of the engine's short aliases (`f32`, `u64`...), ignoring `const` and `&`
	 * @param type     C++ type text
	 * @param aliases  Alias names to accept
	 * @return True on an exact match
	 */
	private static bool IsAlias(string type, params string[] aliases)
	{
		var bare = type.Replace("const", "").Replace("&", "").Trim();
		return aliases.Contains(bare);
	}

	/**
	 * @brief Inner text of a one-level wrapper like `std::optional<...>`
	 * @param type    Type text
	 * @param prefix  Wrapper including its `<`
	 * @return The text between the prefix and the final `>`, or null if @p type isn't wrapped that way
	 */
	private static string? Unwrap(string type, string prefix) =>
		type.StartsWith(prefix, StringComparison.Ordinal) && type.EndsWith('>') ? type[prefix.Length..^1] : null;

	/**
	 * @brief LuaLS function type of a reflected method, e.g. `fun(self: Spinner, speed?: number): boolean`
	 *
	 * Parameters with a C++ default become optional (`?`). A void return
	 * leaves the `: type` part off.
	 *
	 * @param className  Node name, used for `self`
	 * @param method     The method
	 * @return The `fun(...)` annotation
	 */
	public static string ForMethod(string className, Method method)
	{
		var parameters = new List<string> { $"self: {className}" };
		foreach (var parameter in method.Parameters) {
			var optional = parameter.Default is null ? "" : "?";
			parameters.Add($"{parameter.Name}{optional}: {ForCppType(parameter.Type)}");
		}

		var returns = ForCppType(method.ReturnType);
		var signature = $"fun({string.Join(", ", parameters)})";
		return returns == "nil" ? signature : $"{signature}: {returns}";
	}

	// the lua side only has Signal0 to Signal4
	/**
	 * @brief Lua type of a signal member: `Signal0` to `Signal4<...>` by argument count
	 *
	 * More than four arguments falls back to `Signal0`; the C++ side rejects
	 * that with a static_assert anyway.
	 *
	 * @param signal  The signal
	 * @return The LuaLS type
	 */
	public static string ForSignal(Signal signal)
	{
		var arguments = signal.Arguments.Select(ForCppType).ToList();
		return arguments.Count is >= 1 and <= 4
			? $"Signal{arguments.Count}<{string.Join(", ", arguments)}>"
			: "Signal0";
	}

	// null means lua cannot see the type and readable false means lua cannot send it
	/**
	 * @fn ForEventField(string cpp, IReadOnlyCollection<string> enumNames)
	 * @brief Lua type of an event field, or null when Lua can't represent it at all
	 *
	 * This is the strict list: whole-type matches after removing spaces,
	 * leading `const`, `std::` and `glm::`. Supported are the scalar types and
	 * aliases, `std::string`, `vec2/3/4` (and the `ivec` versions, read as
	 * float vectors), `quat`, `UID`, `Handle<T>`, `Box<Node>` / `Node*`,
	 * enums of the same header, and `std::vector` of any of those. Every type
	 * this returns is readable today; the flag exists for types Lua could see
	 * but not build.
	 *
	 * @param cpp        Field type including `*` / `&`
	 * @param enumNames  Enums declared in the same header
	 * @return Lua type and readable flag, or null
	 */
	public static (string Lua, bool Readable)? ForEventField(string cpp, IReadOnlyCollection<string> enumNames)
	{
		var bare = cpp.WithoutWhitespace().TrimStartText("const").TrimStartText("std::").TrimStartText("glm::");

		if (Unwrap(bare, "vector<") is { } element) {
			return ForEventField(element, enumNames) is { } inner ? (inner.Lua + "[]", inner.Readable) : null;
		}
		if (bare.StartsWith("assets::Handle<", StringComparison.Ordinal) || bare.StartsWith("Handle<", StringComparison.Ordinal)) {
			return (ForHandle(bare), true);
		}
		if (enumNames.Contains(bare.Bare())) return ("integer", true);

		return bare switch {
			"toast::Box<toast::Node>" or "Box<toast::Node>" or "toast::Box<Node>" or "Box<Node>"
				or "toast::Node*" or "Node*" => ("Node", true),
			"bool" => ("boolean", true),
			"float" or "double" or "f32" or "f64" => ("number", true),
			"char" or "short" or "int" or "long" or "longlong" or "unsigned" or "unsignedint"
				or "unsignedlong" or "unsignedlonglong" or "int8_t" or "int16_t" or "int32_t" or "int64_t"
				or "uint8_t" or "uint16_t" or "uint32_t" or "uint64_t" or "size_t"
				or "i8" or "i16" or "i32" or "i64" or "u8" or "u16" or "u32" or "u64" or "isize" or "usize" => ("integer", true),
			"string" => ("string", true),
			"vec2" or "ivec2" => ("vec2", true),
			"vec3" or "ivec3" => ("vec3", true),
			"vec4" or "ivec4" => ("vec4", true),
			"quat" or "quaternion" => ("quat", true),
			"toast::UID" or "UID" => ("UID", true),
			_ => null,
		};
	}
}

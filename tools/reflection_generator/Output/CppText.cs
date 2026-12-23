/**
 * @file CppText.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Small C++ literal builders the templates call
 * @ingroup tool_reflect
 */

using ReflectionGenerator.Model;

namespace ReflectionGenerator.Output;

/**
 * @brief Formats model data as C++ initializer text
 * @ingroup tool_reflect
 */
internal static class CppText
{
	/**
	 * @brief Formats attributes as a brace initializer for the engine's attribute map
	 *
	 * `[[Range(0, 10), Unit("m")]]` becomes
	 * `{{"Range", {"0", "10"}}, {"Unit", {"m"}}}`. Arguments aren't escaped,
	 * so a `"` or `\` inside an attribute argument breaks the generated code.
	 *
	 * @param attributes  Attributes of a field, method or node
	 * @return The initializer text
	 */
	public static string Attributes(AttributeList attributes)
	{
		var entries = attributes.ByName().Select(a => "{\"" + a.Key + "\", {" + string.Join(", ", a.Value.Select(v => "\"" + v + "\"")) + "}}");
		return "{{" + string.Join(", ", entries) + "}}";
	}

	/**
	 * @brief Formats a list of `&typeid(std::decay_t<T>)` for method parameter or signal argument types
	 * @param types  C++ type texts
	 * @return The brace initializer
	 */
	public static string TypeIds(IEnumerable<string> types) =>
		"{{" + string.Join(", ", types.Select(t => $"&typeid(std::decay_t<{t}>)")) + "}}";

	/**
	 * @brief Formats a parameter's default value as an optional string literal
	 * @param value  The default as source text, or null
	 * @return `std::nullopt` or `std::optional<std::string_view>{"..."}`
	 */
	public static string DefaultValue(string? value) =>
		value is null ? "std::nullopt" : $"std::optional<std::string_view>{{\"{Escape(value)}\"}}";

	/**
	 * @brief Escapes backslashes and double quotes for a C++ string literal
	 * @param text  Raw text
	 * @return The escaped text
	 */
	private static string Escape(string text) => text.Replace("\\", "\\\\").Replace("\"", "\\\"");
}

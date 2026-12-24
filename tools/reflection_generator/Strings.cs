/**
 * @file Strings.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Small string helpers for C++ names and literals
 * @ingroup tool_reflect
 */

namespace ReflectionGenerator;

/**
 * @brief Name and text helpers shared by the parsers and the output writers
 * @ingroup tool_reflect
 */
internal static class Strings
{
	/**
	 * @brief Joins a scope and a name with `::`
	 * @param scope  Namespace or class scope, or null for global
	 * @param name   Unqualified name
	 * @return `scope::name`, or @p name when there's no scope
	 */
	public static string Qualify(string? scope, string name) => scope is null ? name : $"{scope}::{name}";

	// last segment of a qualified name
	/**
	 * @brief Last segment of a qualified name: `toast::Node3D` gives `Node3D`
	 * @param name  Possibly qualified name
	 * @return The part after the last `::`
	 */
	public static string Bare(this string name)
	{
		var cut = name.LastIndexOf("::", StringComparison.Ordinal);
		return cut < 0 ? name : name[(cut + 2)..];
	}

	/**
	 * @brief Removes a prefix once, if present (`m_speed` becomes `speed`)
	 * @param text    Text to trim
	 * @param prefix  Prefix, compared ordinally
	 * @return The text without the prefix
	 */
	public static string WithoutPrefix(this string text, string prefix) =>
		text.StartsWith(prefix, StringComparison.Ordinal) ? text[prefix.Length..] : text;

	// strips the prefix as many times as it repeats
	/**
	 * @brief Removes a prefix as many times as it repeats
	 * @param text    Text to trim
	 * @param prefix  Prefix, compared ordinally
	 * @return The text with no leading copies of @p prefix
	 */
	public static string TrimStartText(this string text, string prefix)
	{
		while (text.StartsWith(prefix, StringComparison.Ordinal)) {
			text = text[prefix.Length..];
		}
		return text;
	}

	/**
	 * @brief Drops every whitespace character, used to compare C++ types written with different spacing
	 * @param text  Text to compact
	 * @return The text without whitespace
	 */
	public static string WithoutWhitespace(this string text) => string.Concat(text.Where(c => !char.IsWhiteSpace(c)));

	// MaterialInstance -> material_instance
	/**
	 * @brief Converts a class name to the default asset type id
	 *
	 * An underscore goes before a capital that follows a lowercase letter or
	 * starts a new word after an acronym, so `HDRTexture` becomes `hdr_texture`.
	 *
	 * @param name  PascalCase name
	 * @return The snake_case name
	 */
	public static string SnakeCase(string name)
	{
		var builder = new System.Text.StringBuilder();
		for (var i = 0; i < name.Length; i++) {
			var c = name[i];
			if (char.IsUpper(c)) {
				if (i > 0 && (char.IsLower(name[i - 1]) || (i + 1 < name.Length && char.IsLower(name[i + 1])))) builder.Append('_');
				builder.Append(char.ToLowerInvariant(c));
			} else {
				builder.Append(c);
			}
		}
		return builder.ToString();
	}

	// a C++ string literal
	/**
	 * @brief Quotes text as a C++ string literal, escaping backslashes and quotes
	 * @param text  Raw text
	 * @return The literal, quotes included
	 */
	public static string Literal(string text) => "\"" + text.Replace("\\", "\\\\").Replace("\"", "\\\"") + "\"";
}

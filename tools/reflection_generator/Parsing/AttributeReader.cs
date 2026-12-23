/**
 * @file AttributeReader.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Reads `[[...]]` attribute lists off a tree-sitter declaration node
 * @ingroup tool_reflect
 */

using ReflectionGenerator.Model;
using TreeSitter;

namespace ReflectionGenerator.Parsing;

/**
 * @brief Turns C++11 attribute syntax into an AttributeList
 *
 * Compilers ignore attributes they don't know (MSVC warns, which the engine
 * silences with `/wd5030` and `/wd5222`), so `[[Reflect, Name("Speed")]]` is
 * legal C++ that only this tool gives meaning to.
 *
 * @ingroup tool_reflect
 */
internal static class AttributeReader
{
	/**
	 * @brief Collects every attribute in every `[[...]]` directly on a declaration
	 *
	 * Several lists add up: `[[Reflect]] [[Name("A")]]` is the same as
	 * `[[Reflect, Name("A")]]`. Namespaced attributes (`[[toast::x]]`) and
	 * nested calls aren't handled here; `ToastAsset(...)` options are read by
	 * StructParser.
	 *
	 * @param declaration  A class specifier, field declaration or function declaration
	 * @return The attributes in source order
	 */
	public static AttributeList Read(Node declaration)
	{
		var attributes = new List<CppAttribute>();

		foreach (var list in declaration.ChildrenOfKind("attribute_declaration")) {
			foreach (var attribute in list.ChildrenOfKind("attribute")) {
				var name = attribute.Field("name");
				if (name is null) continue;

				var args = name.NextNamedSibling is { } argumentList
					? argumentList.Children.Where(a => a.IsNamed).Select(a => Unquote(a.Str())).ToList()
					: [];
				attributes.Add(new CppAttribute(name.Str(), args));
			}
		}

		return new AttributeList(attributes);
	}

	// string literal nodes come with their quotes
	/**
	 * @brief Strips one pair of matching `"` or `'` quotes, escapes inside aren't decoded
	 * @param argument  Argument source text
	 * @return The text inside the quotes, or the trimmed text when it isn't quoted
	 */
	private static string Unquote(string argument)
	{
		var text = argument.Trim();
		var quoted = text.Length >= 2 && text[0] == text[^1] && text[0] is '"' or '\'';
		return quoted ? text[1..^1] : text;
	}
}

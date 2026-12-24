/**
 * @file TemplateArgs.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Splits the template arguments out of a type name
 * @ingroup tool_reflect
 */

using System.Text;

namespace ReflectionGenerator.Parsing;

/**
 * @brief Text-level template argument splitter
 * @ingroup tool_reflect
 */
internal static class TemplateArgs
{
	/**
	 * @brief Splits `Signal<int, std::map<a, b>>` into `int` and `std::map<a, b>`
	 *
	 * Takes the text between the first `<` and the last `>` and splits it at
	 * commas that aren't nested inside other angle brackets. It doesn't know
	 * about parentheses, so a comma inside `std::function<void(int, int)>`
	 * splits wrongly.
	 *
	 * @param typeName  Type text
	 * @return The trimmed arguments, empty when there are no angle brackets
	 */
	public static IReadOnlyList<string> Split(string typeName)
	{
		var start = typeName.IndexOf('<');
		var end = typeName.LastIndexOf('>');
		if (start < 0 || end < 0 || start >= end) return [];

		var args = new List<string>();
		var current = new StringBuilder();
		var depth = 0;

		void Flush()
		{
			var text = current.ToString().Trim();
			if (text.Length > 0) args.Add(text);
			current.Clear();
		}

		foreach (var c in typeName[(start + 1)..end]) {
			switch (c) {
				case '<': depth++; current.Append(c); break;
				case '>': depth--; current.Append(c); break;
				case ',' when depth == 0: Flush(); break;
				default: current.Append(c); break;
			}
		}
		Flush();
		return args;
	}
}

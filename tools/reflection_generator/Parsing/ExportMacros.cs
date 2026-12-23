/**
 * @file ExportMacros.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Removes DLL export macros before parsing
 * @ingroup tool_reflect
 */

using System.Text.RegularExpressions;

namespace ReflectionGenerator.Parsing;

/**
 * @brief Strips `*_API` macros and `__declspec(dllexport/dllimport)` from header text
 * @ingroup tool_reflect
 */
internal static partial class ExportMacros
{
	// tree-sitter reads export macros as identifiers and loses the next field
	/**
	 * @brief Removes every export macro so tree-sitter sees plain C++
	 *
	 * Any all-caps identifier ending in `_API` followed by whitespace goes,
	 * which covers `TOAST_API`, `DUMMY_API` and every extension's
	 * `<NAMESPACE>_API`. It's a text replace, so it also hits a matching word
	 * inside a comment or string, which is harmless for parsing.
	 *
	 * @param source  Header text
	 * @return The text without the macros
	 */
	public static string Strip(string source) => ExportMacro().Replace(source, "")
		.Replace("__declspec(dllexport) ", "")
		.Replace("__declspec(dllimport) ", "");

	/**
	 * @brief Source-generated regex for `\bNAME_API\s+`
	 * @return The compiled pattern
	 */
	[GeneratedRegex(@"\b[A-Z][A-Z0-9_]*_API\s+")]
	private static partial Regex ExportMacro();
}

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
	 * @brief Blanks out every export macro so tree-sitter sees plain C++
	 *
	 * Any all-caps identifier ending in `_API` followed by whitespace goes,
	 * which covers `TOAST_API`, `DUMMY_API` and every extension's
	 * `<NAMESPACE>_API`. Spaces take its place, so lines and columns stay what
	 * they are in the file. Comments and strings are left alone.
	 *
	 * @param source  Header text
	 * @return Text of the same length without the macros
	 */
	public static string Strip(string source) => ExportMacro().Replace(source, match =>
		match.Groups["macro"].Success ? new string(match.Value.Select(c => c is '\n' or '\r' ? c : ' ').ToArray()) : match.Value);

	/**
	 * @brief Source-generated regex for `NAME_API` and `__declspec(...)`, and for the comments and strings to step over
	 * @return The compiled pattern, the group `macro` is only set for a macro
	 */
	[GeneratedRegex(@"//[^\n]*|/\*.*?\*/|""(?:\\.|[^""\\\n])*""|'(?:\\.|[^'\\\n])'|(?<macro>\b[A-Z][A-Z0-9_]*_API\s+|__declspec\(dll(?:export|import)\) )", RegexOptions.Singleline)]
	private static partial Regex ExportMacro();
}

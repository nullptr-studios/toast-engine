/**
 * @file HeaderFinder.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Finds the headers worth parsing under the `--input` folders
 * @ingroup tool_reflect
 */

namespace ReflectionGenerator.Parsing;

/**
 * @brief Cheap pre-filter in front of tree-sitter
 * @ingroup tool_reflect
 */
internal static class HeaderFinder
{
	/**
	 * @brief Lists `.hpp` files that mention `ToastNode`, `Event<`, `ToastStruct` or `ToastAsset`
	 *
	 * Only `.hpp` counts: a node declared in a `.h` or `.cpp` is never seen.
	 * Files are sorted ordinally per folder so output doesn't change between
	 * machines. The text match is loose on purpose; a false hit only costs a
	 * parse.
	 *
	 * @param inputDirs  Folders to search recursively, in order
	 * @return Header paths; unreadable files are skipped silently
	 */
	public static IReadOnlyList<string> Find(IEnumerable<string> inputDirs)
	{
		var found = new List<string>();
		foreach (var dir in inputDirs) {
			// sorted so the generated files do not shuffle between machines
			var headers = Directory.EnumerateFiles(dir, "*.hpp", SearchOption.AllDirectories)
				.Where(path => path.EndsWith(".hpp", StringComparison.Ordinal))
				.Order(StringComparer.Ordinal);

			foreach (var path in headers) {
				if (ReadOrNull(path) is { } content && (content.Contains("ToastNode") || content.Contains("Event<") || content.Contains("ToastStruct") || content.Contains("ToastAsset"))) {
					found.Add(path);
				}
			}
		}
		return found;
	}

	/**
	 * @brief Reads a file, or returns null on an I/O or permission error
	 * @param path  File to read
	 * @return The text, or null
	 */
	private static string? ReadOrNull(string path)
	{
		try {
			return File.ReadAllText(path);
		} catch (IOException) {
			return null;
		} catch (UnauthorizedAccessException) {
			return null;
		}
	}
}

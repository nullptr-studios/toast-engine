/**
 * @file OutputFile.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Writes generated files without touching unchanged ones
 * @ingroup tool_reflect
 */

using System.Text;

namespace ReflectionGenerator.Output;

/**
 * @brief File output helper shared by every writer
 * @ingroup tool_reflect
 */
internal static class OutputFile
{
	// identical content keeps its timestamp so nothing downstream rebuilds
	/**
	 * @brief Writes UTF-8 (no BOM) text to a file, but only if the bytes differ
	 *
	 * Unchanged files keep their timestamp, so the C++ build doesn't
	 * recompile everything that includes a generated header on every run.
	 * Parent folders are created as needed.
	 *
	 * @param path     Destination file
	 * @param content  Text to write; templates already normalized it to LF
	 */
	public static void WriteIfChanged(string path, string content)
	{
		var bytes = new UTF8Encoding(false).GetBytes(content);
		try {
			if (File.Exists(path) && File.ReadAllBytes(path).AsSpan().SequenceEqual(bytes)) return;

			var directory = Path.GetDirectoryName(Path.GetFullPath(path));
			if (directory is not null) Directory.CreateDirectory(directory);
			File.WriteAllBytes(path, bytes);
		} catch (Exception e) when (e is IOException or UnauthorizedAccessException) {
			throw new GeneratorException($"cannot write '{path}': {e.Message}");
		}
	}
}

/**
 * @file Program.cs
 * @author Xein
 * @date 10 Dec 2026
 * @brief Entry point of `reflection_generator`, the tool that turns `[[ToastNode]]` headers into reflection code
 *
 * You normally never run it yourself: the `toast.reflect` xmake rule runs it
 * in `before_build` of every module (the engine, each extension, the game).
 *
 * @ingroup tool_reflect
 * @see @ref tools_reflection
 */

using System.Text;

namespace ReflectionGenerator;

/**
 * @brief Command-line entry point
 * @ingroup tool_reflect
 */
internal static class Program
{
	/**
	 * @brief Parses the options and runs the Pipeline
	 *
	 * A GeneratorException prints `error: <message>` on stderr and exits with
	 * 1, which fails the xmake build. Any other exception crashes with a .NET
	 * stack trace; that's a generator bug, not a problem in your headers.
	 *
	 * @param args  Command line, see Options.Usage
	 * @return 0 on success or `--help`, 1 on a generator error
	 */
	private static int Main(string[] args)
	{
		Console.OutputEncoding = new UTF8Encoding(false);

		if (args.Contains("--help") || args.Contains("-h")) {
			Console.WriteLine(Options.Usage);
			return 0;
		}

		try {
			new Pipeline(Options.Parse(args)).Run();
			return 0;
		} catch (GeneratorException e) {
			Console.Error.WriteLine($"error: {e.Message}");
			return 1;
		}
	}
}

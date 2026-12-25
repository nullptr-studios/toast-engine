/**
 * @file Pipeline.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief One generator run: find headers, parse them, write reflect.json, the C++ and the Lua stubs
 * @ingroup tool_reflect
 */

using ReflectionGenerator.Analysis;
using ReflectionGenerator.Model;
using ReflectionGenerator.Output;
using ReflectionGenerator.Parsing;
using ReflectionGenerator.Rules;
using Spectre.Console;

namespace ReflectionGenerator;

/**
 * @brief The whole generator run for one module
 *
 * Every output goes through OutputFile.WriteIfChanged(), so a run that
 * changes nothing touches no timestamps and xmake rebuilds nothing.
 *
 * @ingroup tool_reflect
 */
internal sealed class Pipeline(Options options)
{
	/**
	 * @brief Runs the generator
	 *
	 * Throws GeneratorException for a missing `--input` or `--output`
	 * directory, a rule broken in a header (Rules.Validation) or a template
	 * error. Unreadable headers and unwritable database or stub files are
	 * warnings: the run carries on and prints them at the end. A failure to
	 * write the generated C++ is an error.
	 */
	public void Run()
	{
		CheckDirectories();

		// Header discovery is a cheap text search (HeaderFinder); only the
		// files that mention one of the markers get parsed with tree-sitter.
		var headers = HeaderFinder.Find(options.Inputs);
		if (headers.Count == 0) {
			Warn("no [[ToastNode]] headers found in the given --input directories");
		}

		IReadOnlyList<NodeType> ordered = [];

		// The progress bar has one step per header plus three for the
		// outputs. It's AutoClear, so a successful build log only keeps the
		// one summary line printed below. Warnings are buffered in m_messages
		// and printed in the finally block, after the bar is gone, so they
		// aren't drawn over; that also covers a run that throws halfway.
		try {
			AnsiConsole.Progress()
				.AutoClear(true)
				.Columns(new BarColumn())
				.Start(ctx => {
					var task = ctx.AddTask("starting", maxValue: headers.Count + 3);
					void Step(string what) {
						task.Description = what;
						task.Increment(1);
					}

					var (nodes, events, structs, assets) = ParseHeaders(headers, Step);

					// reflect.json keeps header order; the C++ needs parents first
					// because each generated header includes its parent's.
					Step("database");
					WriteOrWarn(options.Database, Database.Serialize(options.Module, options.Namespace, nodes, events, structs, assets));

					ordered = InheritanceOrder.Sort(nodes);
					var templates = new Templates();

					Step("cpp");
					new CppOutput(templates, options.Output, options.RegisterFn, options.SplitTypeInfo, options.ApiMacro).Write(ordered, events, structs, assets);

					Step("lua stubs");
					var lua = new LuaOutput(templates, options.LuaSources ? options.IncludeRoot : null);
					if (options.LuaStubs is { } luaStubs) {
						WriteOrWarn(luaStubs, lua.NodeStubs(ordered, structs));
					}
					if (options.EventLuaStubs is { } eventLuaStubs) {
						WriteOrWarn(eventLuaStubs, lua.EventStubs(events));
					}
				});
		} finally {
			foreach (var message in m_messages) Console.Error.WriteLine(message);
		}

		if (!Console.IsOutputRedirected) Console.WriteLine($"refgen: generated {ordered.Count} type(s) -> '{options.Output}' (fn: {options.RegisterFn})");
	}

	private readonly List<string> m_messages = [];

	private void CheckDirectories()
	{
		foreach (var input in options.Inputs.Where(input => !Directory.Exists(input))) {
			throw new GeneratorException($"--input '{input}' is not a directory");
		}
		if (!Directory.Exists(options.Output)) {
			throw new GeneratorException($"--output '{options.Output}' is not a directory");
		}
	}

	/**
	 * @fn ParseHeaders(IEnumerable<string> headers, Action<string> step)
	 * @brief Parses every header for nodes, events, structs and assets
	 *
	 * Each header is parsed once per kind (four tree-sitter parses), after the
	 * export macros are stripped. Nodes are validated as they're found, so the
	 * first broken rule stops the run.
	 *
	 * @param headers  Header paths from HeaderFinder, sorted
	 * @param step     Advances the progress bar; gets the include path of the header
	 * @return Everything found, with events deduplicated
	 */
	/** @var Events
	 * @brief Not a member: Doxygen misreads the tuple return type of ParseHeaders()
	 */
	/** @var Structs
	 * @brief Not a member: Doxygen misreads the tuple return type of ParseHeaders()
	 */
	private (List<NodeType> Nodes, List<EventType> Events, List<StructType> Structs, List<AssetType> Assets) ParseHeaders(
		IEnumerable<string> headers, Action<string> step)
	{
		var nodes = new List<NodeType>();
		var events = new List<EventType>();
		var structs = new List<StructType>();
		var assets = new List<AssetType>();

		foreach (var header in headers) {
			var includePath = IncludePath(header);
			step(includePath);

			string source;
			try {
				source = File.ReadAllText(header);
			} catch (Exception e) when (e is IOException or UnauthorizedAccessException) {
				m_messages.Add($"error reading '{header}': {e.Message}");
				continue;
			}

			// tree-sitter doesn't know `GAME_API` is a macro and would misparse
			// `class [[ToastNode]] GAME_API Foo`, so the macros go first. The
			// stripped text is only used for parsing; nothing writes it back.
			// Every `--attribute` marker is appended to each node here, after
			// validation, so a marker can't trip the reserved-name checks.
			var text = ExportMacros.Strip(source);

			foreach (var node in NodeParser.Parse(text, includePath)) {
				Validation.Check(node);
				nodes.Add(node with { Attributes = options.Attributes.Aggregate(node.Attributes, (list, name) => list.WithMarker(name)) });
			}
			events.AddRange(EventParser.Parse(text, includePath));
			structs.AddRange(StructParser.ParseStructs(text, includePath));
			assets.AddRange(StructParser.ParseAssets(text, includePath));
		}

		return (nodes, DistinctEvents(events), structs, assets);
	}

	// the same event can be seen from several headers
	/**
	 * @brief Keeps one event per qualified name, sorted by name
	 * @param events  Events from every header
	 * @return The deduplicated list, the registration order follows it
	 */
	private List<EventType> DistinctEvents(IEnumerable<EventType> events)
	{
		var distinct = events
			.OrderBy(e => e.QualifiedName, StringComparer.Ordinal)
			.GroupBy(e => e.QualifiedName)
			.Select(group => group.First())
			.ToList();

		return distinct;
	}

	// the include has to be relative to the include root to work from anywhere
	/**
	 * @brief Path the generated code uses to `#include` a header
	 * @param file  Header path on disk
	 * @return The path relative to `--include-root` with forward slashes, or just the file name when there's no root or the file is outside it
	 */
	private string IncludePath(string file)
	{
		if (options.IncludeRoot is { } root) {
			var relative = Path.GetRelativePath(root, file);
			var outside = relative == ".." || relative.StartsWith(".." + Path.DirectorySeparatorChar, StringComparison.Ordinal);
			if (!outside && !Path.IsPathRooted(relative)) return relative.Replace('\\', '/');
		}
		return Path.GetFileName(file);
	}

	/**
	 * @brief Writes a file, turning a write failure into a warning
	 * @param path     Output file
	 * @param content  New content
	 */
	private void WriteOrWarn(string path, string content)
	{
		try {
			OutputFile.WriteIfChanged(path, content);
		} catch (GeneratorException e) {
			Warn(e.Message);
		}
	}

	/**
	 * @brief Queues `warning: <message>` for the end of the run
	 * @param message  Text after the prefix
	 */
	private void Warn(string message) => m_messages.Add($"warning: {message}");
}

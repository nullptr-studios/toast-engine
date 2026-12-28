/**
 * @file Options.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Command-line options of the reflection generator
 * @ingroup tool_reflect
 */

namespace ReflectionGenerator;

/**
 * @brief Parsed command line, every flag takes `--flag value` or `--flag=value`
 *
 * What `toast.reflect` passes for a module named `game`:
 * @code{.unparsed}
 * reflection_generator --database build/.../reflect/game/reflect.json
 *     --output build/.../include/generated/game --include-root <module>/src
 *     --register-fn registerModuleTypes --module com.me.game --namespace game
 *     --api-macro GAME_API --lua-stubs .../types.d.lua --event-lua-stubs .../events.d.lua
 *     --lua-sources --input <module>/src
 * @endcode
 *
 * @ingroup tool_reflect
 */
internal sealed class Options
{
	public const string Usage = """
		usage: reflection_generator --database <file> --output <dir> --input <dir>... [options]

		  --database <file>          json metadata output
		  --output <dir>             where generated c++ is written
		  --input <dir>              folder searched for headers, repeatable
		  --include-root <dir>       headers are included relative to this folder
		  --register-fn <name>       registration function name, default registerEngineTypes
		  --split-typeinfo           emit type_info into one cpp per node
		  --api-macro <name>         export macro of the module, nodeTypeInfo<T> is exported with it, default TOAST_API
		  --attribute <name>         attribute added to every node, repeatable
		  --lua-stubs <file>         lua types for the reflected nodes
		  --event-lua-stubs <file>   lua types for the events
		  --lua-sources              link the lua stubs to the headers with absolute paths, for stubs that stay on this machine
		  --module <id>              id of the module (engine, the game or an extension id), written to the json
		  --namespace <name>         lua and C++ namespace of the module, written to the json
		""";

	public string Database { get; private set; } = "";
	public string Output { get; private set; } = "";
	public List<string> Inputs { get; } = [];
	public string? IncludeRoot { get; private set; }
	public string RegisterFn { get; private set; } = "registerEngineTypes";
	public bool SplitTypeInfo { get; private set; }
	public string ApiMacro { get; private set; } = "TOAST_API";
	public List<string> Attributes { get; } = [];
	public string? LuaStubs { get; private set; }
	public string? EventLuaStubs { get; private set; }
	public bool LuaSources { get; private set; }
	public string Module { get; private set; } = "engine";
	public string Namespace { get; private set; } = "toast";

	/**
	 * @brief Parses a command line
	 *
	 * Throws a GeneratorException for an unknown flag, a flag missing its
	 * value (`--output needs a value`) or a missing `--database` or `--output`.
	 * Directory checks happen later, in Pipeline.Run().
	 *
	 * @param args  Arguments without the program name
	 * @return The options
	 */
	public static Options Parse(IReadOnlyList<string> args)
	{
		var options = new Options();
		for (var i = 0; i < args.Count; i++) {
			var (flag, inlineValue) = SplitFlag(args[i]);

			string Value() => inlineValue ?? (++i < args.Count ? args[i] : throw new GeneratorException($"{flag} needs a value"));

			switch (flag) {
				case "--database": options.Database = Value(); break;
				case "--output": options.Output = Value(); break;
				case "--input": options.Inputs.Add(Value()); break;
				case "--include-root": options.IncludeRoot = Value(); break;
				case "--register-fn": options.RegisterFn = Value(); break;
				case "--split-typeinfo": options.SplitTypeInfo = true; break;
				case "--api-macro": options.ApiMacro = Value(); break;
				case "--attribute": options.Attributes.Add(Value()); break;
				case "--lua-stubs": options.LuaStubs = Value(); break;
				case "--event-lua-stubs": options.EventLuaStubs = Value(); break;
				case "--lua-sources": options.LuaSources = true; break;
				case "--module": options.Module = Value(); break;
				case "--namespace": options.Namespace = Value(); break;
				default: throw new GeneratorException($"unknown argument '{args[i]}'\n{Usage}");
			}
		}

		if (options.Database.Length == 0) throw new GeneratorException($"--database is required\n{Usage}");
		if (options.Output.Length == 0) throw new GeneratorException($"--output is required\n{Usage}");
		return options;
	}

	/**
	 * @fn SplitFlag(string arg)
	 * @brief Splits `--flag=value` into its two halves
	 * @param arg  One argument
	 * @return The flag and its inline value, or the whole argument and null when there's no `=`
	 */
	private static (string Flag, string? Value) SplitFlag(string arg)
	{
		var eq = arg.IndexOf('=');
		return arg.StartsWith("--", StringComparison.Ordinal) && eq > 0 ? (arg[..eq], arg[(eq + 1)..]) : (arg, null);
	}
}

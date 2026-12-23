/**
 * @file Templates.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Loads and renders the Scriban templates that produce every output file
 * @ingroup tool_reflect
 */

using System.Reflection;
using Scriban;
using Scriban.Parsing;
using Scriban.Runtime;
using Scriban.Syntax;

namespace ReflectionGenerator.Output;

/**
 * @brief Scriban template cache and renderer
 *
 * Templates are embedded in the exe, but a `Templates/<name>` file next to
 * the exe wins, so you can tweak generated code without rebuilding the
 * tool. Model properties are exposed with Scriban's default snake_case
 * renaming, so `node.QualifiedName` is `node.qualified_name` in a template.
 *
 * @ingroup tool_reflect
 * @mainthread Not thread-safe: the cache is a plain dictionary.
 */
internal sealed class Templates
{
	private readonly Dictionary<string, Template> m_parsed = [];

	/**
	 * @brief Renders a template with one global variable
	 *
	 * Strict mode is on: an unknown variable or member is an error rather
	 * than an empty string. The result is normalized to LF.
	 *
	 * @param file      Template file name, e.g. `node.generated.hpp.scriban`
	 * @param variable  Name of the global the template reads (`node`, `registry`, `nodes`...)
	 * @param model     Value bound to that name
	 * @return The rendered text
	 */
	public string Render(string file, string variable, object model) => Render(file, new ScriptObject { [variable] = model });

	/**
	 * @brief Renders a template with two globals
	 * @param file             Embedded template name
	 * @param variable     First global's name
	 * @param model      First global
	 * @param variable2   Second global's name
	 * @param model2     Second global
	 * @return The rendered text with `\n` line endings
	 */
	public string Render(string file, string variable, object model, string variable2, object model2) =>
		Render(file, new ScriptObject { [variable] = model, [variable2] = model2 });

	/**
	 * @brief Renders a template with any number of globals
	 * @param file     Embedded template name
	 * @param globals  Variable name to model
	 * @return The rendered text with `\n` line endings
	 */
	public string Render(string file, IReadOnlyDictionary<string, object> globals)
	{
		var script = new ScriptObject();
		foreach (var (name, model) in globals) script[name] = model;
		return Render(file, script);
	}

	/**
	 * @brief Renders a template with the given globals
	 * @param file     Embedded template name
	 * @param globals  The template's variables
	 * @return The rendered text with `\n` line endings
	 */
	private string Render(string file, ScriptObject globals)
	{
		var context = new TemplateContext {
			TemplateLoader = new EmbeddedLoader(),
			// a typo in a template must fail loudly instead of rendering nothing
			StrictVariables = true,
			EnableRelaxedMemberAccess = false,
		};
		context.PushGlobal(globals);

		try {
			return Parse(file).Render(context).Replace("\r\n", "\n");
		} catch (ScriptRuntimeException e) {
			throw new GeneratorException($"template {file}: {e.Message}");
		}
	}

	/**
	 * @brief Parses a template once and caches it, syntax errors throw a GeneratorException
	 * @param file  Template file name
	 * @return The parsed template
	 */
	private Template Parse(string file)
	{
		if (m_parsed.TryGetValue(file, out var cached)) return cached;

		var template = Template.Parse(EmbeddedLoader.Read(file), file);
		if (template.HasErrors) {
			throw new GeneratorException($"template {file}: {string.Join("; ", template.Messages)}");
		}
		return m_parsed[file] = template;
	}

	/**
	 * @brief Template loader for `{{ include }}`: disk override first, then the embedded resource
	 * @ingroup tool_reflect
	 */
	private sealed class EmbeddedLoader : ITemplateLoader
	{
		/**
		 * @brief Reads a template's text, LF-normalized
		 * @param name  Template file name, also its manifest resource name
		 * @return The template text, throws a GeneratorException if neither source has it
		 */
		public static string Read(string name)
		{
			var onDisk = Path.Combine(AppContext.BaseDirectory, "Templates", name);
			if (File.Exists(onDisk)) {
				return File.ReadAllText(onDisk).Replace("\r\n", "\n");
			}
			using var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream(name)
				?? throw new GeneratorException($"template '{name}' was not found in {Path.GetDirectoryName(onDisk)}");
			using var reader = new StreamReader(stream);
			return reader.ReadToEnd().Replace("\r\n", "\n");
		}

		/**
		 * @brief Resolves an include name; names are used as-is
		 * @param context       Render context (unused)
		 * @param callerSpan    Location of the include (unused)
		 * @param templateName  Name given to `include`
		 * @return The same name
		 */
		public string GetPath(TemplateContext context, SourceSpan callerSpan, string templateName) => templateName;

		/**
		 * @brief Loads an included template
		 * @param context       Render context (unused)
		 * @param callerSpan    Location of the include (unused)
		 * @param templatePath  Name from GetPath()
		 * @return The template text
		 */
		public string Load(TemplateContext context, SourceSpan callerSpan, string templatePath) => Read(templatePath);

		/**
		 * @brief Async form of Load(); completes synchronously
		 * @param context       Render context (unused)
		 * @param callerSpan    Location of the include (unused)
		 * @param templatePath  Name from GetPath()
		 * @return The template text
		 */
		public ValueTask<string?> LoadAsync(TemplateContext context, SourceSpan callerSpan, string templatePath) =>
			new((string?)Read(templatePath));
	}
}

/**
 * @file LuaOutput.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Builds the LuaLS stub files (`types.d.lua`, `events.d.lua`) for editor completion
 * @ingroup tool_reflect
 */

using ReflectionGenerator.Analysis;
using ReflectionGenerator.Model;
using ReflectionGenerator.Rules;

namespace ReflectionGenerator.Output;

/**
 * @brief One `---@field` line: a name and its Lua type
 * @param Name     Member name as Lua sees it
 * @param LuaType  LuaLS type annotation
 * @param Doc      `---` lines that go above it, each ended with LF, or empty
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record LuaMember(string Name, string LuaType, string Doc);

/**
 * @brief One reflected method, declared as a function so its parameters can be described
 * @param Name        Method name
 * @param Parameters  Parameter names, `a, b`
 * @param Doc         `---` lines that go above it, `---@param` and `---@return` included
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record LuaMethod(string Name, string Parameters, string Doc);

/**
 * @brief Template model for one node's or struct's `---@class`
 * @param Name         Class name without namespace
 * @param Inheritance  ` : Parent` or empty
 * @param Doc          `---` lines that go above the class
 * @param Fields       Visible fields, `m_` prefix stripped, and the signals as `SignalN<...>`
 * @param Methods      Reflected methods
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record LuaClassView(string Name, string Inheritance, string Doc, IReadOnlyList<LuaMember> Fields, IReadOnlyList<LuaMethod> Methods)
{
	// Dotted path of the type marker and the lines above it, only nodes have one.
	public string Marker { get; init; } = Name;
	public string MarkerDoc { get; init; } = "";
}

/**
 * @brief Template model for one event's stub
 * @param Name           Event name without namespace
 * @param Doc            `---` lines that go above the class
 * @param DescriptorDoc  `---` lines that go above its entry in `Events`
 * @param Fields         Fields with their Lua types (`any` when unknown)
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record LuaEventView(string Name, string Doc, string DescriptorDoc, IReadOnlyList<LuaMember> Fields);

/**
 * @brief Renders the Lua stub templates
 *
 * The stubs are annotation-only files for the Lua language server. The
 * toast.reflect xmake rule writes them next to reflect.json, and extensions
 * install them as `lua/<namespace>.types.d.lua`.
 *
 * Every declaration gets its Doxygen comment, and a `---@source` line when
 * there's a source root. Without one, a class says which header it's in.
 *
 * @param templates   Template renderer
 * @param sourceRoot  Folder the headers' include paths are relative to, or null when the stubs leave this machine
 *
 * @ingroup tool_reflect
 * @see @ref scripting_overview
 */
internal sealed class LuaOutput(Templates templates, string? sourceRoot)
{
	// names Lua can't use for a function or a parameter
	private static readonly HashSet<string> Keywords = [
		"and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if", "in", "local", "nil", "not", "or",
		"repeat", "return", "then", "true", "until", "while",
	];

	/**
	 * @brief Renders `types.d.lua` for the given nodes
	 * @param nodes    Nodes in output order, Hidden ones included (only Hidden fields are dropped)
	 * @param structs  `[[ToastStruct]]` types; each becomes a `---@class` describing the table Lua gets
	 * @return The stub text
	 */
	public string NodeStubs(IEnumerable<NodeType> nodes, IEnumerable<StructType> structs)
	{
		// structs reach Lua as plain tables (lua::pushStruct), so each gets a class with its fields and
		// every field, parameter or return value of that type is annotated with it instead of `any`
		var structList = structs.ToList();
		LuaTypes.SetStructs(structList.Select(s => s.Name));
		var structViews = structList.Select(StructStub).ToList();
		var nodeViews = nodes.Select(NodeStub).ToList();
		// every table a marker path goes through (`game`, then `game.ai`), declared once before the markers
		var tables = nodeViews
			.SelectMany(n => {
				var parts = n.Marker.Split('.');
				return Enumerable.Range(1, parts.Length - 1).Select(i => string.Join('.', parts.Take(i)));
			})
			.Distinct()
			.ToList();
		return templates.Render("types.d.lua.scriban", new Dictionary<string, object> {
			["nodes"] = nodeViews, ["structs"] = structViews, ["tables"] = tables,
		});
	}

	/**
	 * @brief Renders `events.d.lua` for the supported events
	 * @param events  Every event; unsupported ones are skipped
	 * @return The stub text
	 */
	public string EventStubs(IEnumerable<EventType> events) =>
		templates.Render("events.d.lua.scriban", "events", events.Where(e => e.Supported).Select(EventStub).ToList());

	/**
	 * @brief Builds the template model for one struct
	 * @param type  The struct
	 * @return Its stub view
	 */
	private LuaClassView StructStub(StructType type)
	{
		var lines = new LuaDoc(type.Origin.Doc).DescriptionWithParams().ToList();
		if (lines.Count > 0) lines.Add("");
		lines.Add("`[[ToastStruct]]`: passed to and from Lua as a plain table with these keys.");
		return new LuaClassView(
			type.Name,
			"",
			ClassDoc(lines, type.SourceFile, type.Origin),
			type.Fields.Select(f => Member(f.Name, LuaTypes.ForStructField(f), type.SourceFile, f.Origin)).ToList(),
			[]);
	}

	/**
	 * @brief Builds the template model for one node
	 * @param node  The node
	 * @return Its stub view
	 */
	private LuaClassView NodeStub(NodeType node)
	{
		var doc = new LuaDoc(node.Origin.Doc);
		// hidden fields are not in the inspector and would shadow builtins like uid() and name()
		var fields = FieldLayout.From(node.Fields).InOrder
			.Where(f => !f.Attributes.Has("Hidden"))
			.Select(f => Member(f.Name.WithoutPrefix("m_"), LuaTypes.ForField(f), node.SourceFile, f.Origin))
			// a function can't be called `end`, so a method like that stays a field
			// LuaLS takes the comment line after a `fun(...)` for more of the type, so there's an empty one for it to take
			.Concat(node.Methods.Where(m => Keywords.Contains(m.Name)).Select(m => Member(m.Name, LuaTypes.ForMethod(node.Name, m) + "\n---", node.SourceFile, m.Origin)))
			.Concat(node.Signals.Select(s => Member(s.Name, LuaTypes.ForSignal(s), node.SourceFile, s.Origin)));

		return new LuaClassView(
			node.Name,
			node.Parent is { } parent ? $" : {parent.Name.Bare()}" : "",
			ClassDoc(doc.DescriptionWithParams(), node.SourceFile, node.Origin),
			fields.ToList(),
			node.Methods.Where(m => !Keywords.Contains(m.Name)).Select(m => Method(m, node.SourceFile)).ToList()) {
			Marker = MarkerPath(node.QualifiedName),
			MarkerDoc = ClassDoc(doc.Brief.Length > 0 ? [doc.Brief] : [], node.SourceFile, node.Origin),
		};
	}

	/**
	 * @brief A field with its comment
	 * @param name        Name in Lua
	 * @param type        Lua type
	 * @param sourceFile  Include path of the header
	 * @param origin      Doc comment and position
	 * @return The member
	 */
	private LuaMember Member(string name, string type, string sourceFile, Origin origin) =>
		new(name, type, LuaDoc.Comment(new LuaDoc(origin.Doc).DescriptionWithParams()) + Source(sourceFile, origin));

	/**
	 * @brief A method with its comment and one annotation per parameter
	 *
	 * The types are the ones LuaTypes.ForMethod() gives. A parameter C++
	 * leaves unnamed becomes `argN`, and one named like a Lua keyword gets a
	 * trailing underscore.
	 *
	 * @param method      The method
	 * @param sourceFile  Include path of the header
	 * @return The method view
	 */
	private LuaMethod Method(Method method, string sourceFile)
	{
		var doc = new LuaDoc(method.Origin.Doc);
		var text = LuaDoc.Comment(doc.Description()) + Source(sourceFile, method.Origin);
		var names = new List<string>();
		foreach (var parameter in method.Parameters) {
			var name = parameter.Name.Length == 0 ? $"arg{names.Count + 1}" : Keywords.Contains(parameter.Name) ? parameter.Name + "_" : parameter.Name;
			names.Add(name);
			text += $"---@param {name}{(parameter.Default is null ? "" : "?")} {LuaTypes.ForCppType(parameter.Type)}{LuaDoc.Tail(doc.Param(parameter.Name))}\n";
		}
		var returns = LuaTypes.ForCppType(method.ReturnType);
		if (returns != "nil") text += $"---@return {returns}{LuaDoc.Tail(doc.Return, isReturn: true)}\n";
		return new LuaMethod(method.Name, string.Join(", ", names), text);
	}

	/**
	 * @brief Comment of a class: its text, then a link to the header or its include path
	 * @param lines       Markdown lines
	 * @param sourceFile  Include path of the header
	 * @param origin      Position of the class
	 * @return `---` lines
	 */
	private string ClassDoc(IReadOnlyList<string> lines, string sourceFile, Origin origin)
	{
		var source = Source(sourceFile, origin);
		if (source.Length > 0) return LuaDoc.Comment(lines) + source;
		return LuaDoc.Comment(lines.Count > 0 ? [.. lines, "", $"Declared in `{sourceFile}`."] : [$"Declared in `{sourceFile}`."]);
	}

	/**
	 * @brief The `---@source` line that sends Go to Definition to the header
	 *
	 * LuaLS wants it right above the annotation it belongs to. It takes a
	 * relative path too, but one relative to the stub, and the editor copies
	 * the stubs into the project. So it's an absolute file URI or nothing.
	 *
	 * @param sourceFile  Include path of the header
	 * @param origin      Position of the declaration
	 * @return The line, or empty without a source root or when the header isn't under it
	 */
	private string Source(string sourceFile, Origin origin)
	{
		if (sourceRoot is null || origin.Line == 0) return "";
		var path = Path.GetFullPath(Path.Combine(sourceRoot, sourceFile));
		return File.Exists(path) ? $"---@source {new Uri(path).AbsoluteUri}:{origin.Line}:{origin.Column}\n" : "";
	}

	/**
	 * @brief Where the engine puts a node type's marker in Lua
	 *
	 * Mirrors setQualified() in lua_state.cpp: a type under `toast`, `assets` or
	 * `scripting` becomes a bare global (`toast::Node3D` is `Node3D`); any other
	 * namespace stays as nested tables (`game::ai::Enemy` is `game.ai.Enemy`).
	 *
	 * @param qualified  C++ qualified name
	 * @return The dotted Lua path
	 */
	private static string MarkerPath(string qualified)
	{
		var parts = qualified.TrimStart(':').Split("::");
		if (parts.Length > 1 && parts[0] is "toast" or "assets" or "scripting") return parts[^1];
		return string.Join('.', parts);
	}

	/**
	 * @brief Builds the template model for one event
	 * @param e  The event
	 * @return Its stub view
	 */
	private LuaEventView EventStub(EventType e)
	{
		var doc = new LuaDoc(e.Origin.Doc);
		return new LuaEventView(
			e.Name,
			ClassDoc(doc.DescriptionWithParams(), e.SourceFile, e.Origin),
			ClassDoc(doc.Brief.Length > 0 ? [doc.Brief] : [], e.SourceFile, e.Origin),
			e.Fields.Select(f => Member(f.Name, f.LuaType ?? "any", e.SourceFile, f.Origin)).ToList());
	}
}

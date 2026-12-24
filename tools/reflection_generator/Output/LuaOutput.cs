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
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record LuaMember(string Name, string LuaType);

/**
 * @brief Template model for one node's `---@class`
 * @param Name         Class name without namespace
 * @param Inheritance  ` : Parent` or empty
 * @param Fields       Visible fields, `m_` prefix stripped
 * @param Methods      Reflected methods as `fun(...)` types
 * @param Signals      Signals as `SignalN<...>` types
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record LuaNodeView(string Name, string Inheritance, IReadOnlyList<LuaMember> Fields, IReadOnlyList<LuaMember> Methods, IReadOnlyList<LuaMember> Signals)
{
	public string Marker { get; init; } = Name;
}

/**
 * @brief Template model for one event's stub
 * @param Name      Event name without namespace
 * @param Sendable  Whether `event.send` accepts it
 * @param Fields    Fields with their Lua types (`any` when unknown)
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record LuaEventView(string Name, bool Sendable, IReadOnlyList<LuaMember> Fields);

/**
 * @brief Renders the Lua stub templates
 *
 * The stubs are annotation-only files for the Lua language server. The
 * toast.reflect xmake rule writes them next to reflect.json, and extensions
 * install them as `lua/<namespace>.types.d.lua`.
 *
 * @ingroup tool_reflect
 * @see @ref scripting_overview
 */
internal static class LuaOutput
{
	/**
	 * @brief Renders `types.d.lua` for the given nodes
	 * @param templates  Template renderer
	 * @param nodes      Nodes in output order, Hidden ones included (only Hidden fields are dropped)
	 * @param structs    `[[ToastStruct]]` types; each becomes a `---@class` describing the table Lua gets
	 * @return The stub text
	 */
	public static string NodeStubs(Templates templates, IEnumerable<NodeType> nodes, IEnumerable<StructType> structs)
	{
		// structs reach Lua as plain tables (lua::pushStruct), so each gets a class with its fields and
		// every field, parameter or return value of that type is annotated with it instead of `any`
		var structList = structs.ToList();
		LuaTypes.SetStructs(structList.Select(s => s.Name));
		var structViews = structList
			.Select(s => new LuaNodeView(s.Name, "", s.Fields.Select(f => new LuaMember(f.Name, LuaTypes.ForStructField(f))).ToList(), [], []))
			.ToList();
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
	 * @param templates  Template renderer
	 * @param events     Every event; unsupported ones are skipped
	 * @return The stub text
	 */
	public static string EventStubs(Templates templates, IEnumerable<EventType> events) =>
		templates.Render("events.d.lua.scriban", "events", events.Where(e => e.Supported).Select(EventStub).ToList());

	/**
	 * @brief Builds the template model for one node
	 * @param node  The node
	 * @return Its stub view
	 */
	private static LuaNodeView NodeStub(NodeType node) => new LuaNodeView(
		node.Name,
		node.Parent is { } parent ? $" : {parent.Name.Bare()}" : "",
		// hidden fields are not in the inspector and would shadow builtins like uid() and name()
		FieldLayout.From(node.Fields).InOrder
			.Where(f => !f.Attributes.Has("Hidden"))
			.Select(f => new LuaMember(f.Name.WithoutPrefix("m_"), LuaTypes.ForField(f)))
			.ToList(),
		node.Methods.Select(m => new LuaMember(m.Name, LuaTypes.ForMethod(node.Name, m))).ToList(),
		node.Signals.Select(s => new LuaMember(s.Name, LuaTypes.ForSignal(s))).ToList()) { Marker = MarkerPath(node.QualifiedName) };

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
	private static LuaEventView EventStub(EventType e) => new(
		e.Name,
		e.Sendable,
		e.Fields.Select(f => new LuaMember(f.Name, f.LuaType ?? "any")).ToList());
}

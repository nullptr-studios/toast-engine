/**
 * @file TickFunctions.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief The node lifecycle methods the generator detects by name
 * @ingroup tool_reflect
 */

namespace ReflectionGenerator.Rules;

/**
 * @brief One lifecycle method and the flag it sets in the generated `tick_functions`
 * @param Method  C++ method name, e.g. `fixedTick`
 * @param Flag    snake_case flag name in the generated code, e.g. `fixed_tick`
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record TickFunction(string Method, string Flag);

/**
 * @brief The table of lifecycle methods
 *
 * Declaring one of these in a node class (no attribute needed) tells the
 * engine to call it; nodes that don't declare `tick` are never ticked.
 *
 * @ingroup tool_reflect
 * @see @ref manual_reflection
 */
internal static class TickFunctions
{
	// keep in step with TickFunctionList in reflect.hpp and this order is the generated order
	public static readonly IReadOnlyList<TickFunction> All = [
		new("load", "load"),
		new("save", "save"),
		new("editorTick", "editor_tick"),
		new("init", "init"),
		new("destroy", "destroy"),
		new("begin", "begin"),
		new("end", "end"),
		new("onEnable", "on_enable"),
		new("onDisable", "on_disable"),
		new("earlyTick", "early_tick"),
		new("tick", "tick"),
		new("fixedTick", "fixed_tick"),
		new("lateFixedTick", "late_fixed_tick"),
		new("lateTick", "late_tick"),
	];

	/**
	 * @brief Tells whether a method name is a lifecycle method
	 * @param method  Method name, case-sensitive
	 * @return True if it's in All
	 */
	public static bool IsTickFunction(string method) => All.Any(t => t.Method == method);
}

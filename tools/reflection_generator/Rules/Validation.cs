/**
 * @file Validation.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Checks a parsed node for mistakes that would break the engine at runtime
 * @ingroup tool_reflect
 */

using ReflectionGenerator.Model;

namespace ReflectionGenerator.Rules;

/**
 * @brief Node validation, a failed check stops the whole run with a GeneratorException
 * @ingroup tool_reflect
 */
internal static class Validation
{
	private static readonly string[] ReservedFieldNames = [
		"m_uid",
		"m_name",
		"m_local_enabled",
		"m_parent",
		"m_source_prefab",
	];

	/**
	 * @brief Rejects reserved field names and `Group("~...")` names
	 *
	 * Groups starting with `~` are reserved for the engine's own inspector
	 * sections. Errors look like
	 * `game::Spinner: reflected field 'm_name' uses a reserved engine member name (only toast::Node may)`.
	 *
	 * @param node  A parsed node, `toast::Node` itself is skipped
	 */
	public static void Check(NodeType node)
	{
		var name = node.QualifiedName;

		// the base node is the one class allowed to own the reserved members
		if (name == "toast::Node") return;

		foreach (var field in node.Fields) {
			if (ReservedFieldNames.Contains(field.Name)) {
				throw new GeneratorException(
					$"{name}: reflected field '{field.Name}' uses a reserved engine member name (only toast::Node may)");
			}

			var group = field.Attributes.FirstArg("Group");
			if (group is not null && group.StartsWith('~')) {
				throw new GeneratorException($"{name}: group name '{group}' may not start with '~' (reserved)");
			}
		}
	}
}

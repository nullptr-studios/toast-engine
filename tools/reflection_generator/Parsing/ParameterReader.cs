/**
 * @file ParameterReader.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Reads the parameter list of a function declarator
 * @ingroup tool_reflect
 */

using ReflectionGenerator.Model;
using TreeSitter;

namespace ReflectionGenerator.Parsing;

/**
 * @brief Parameter list reader shared by NodeParser (methods) and EventParser (constructors)
 * @ingroup tool_reflect
 */
internal static class ParameterReader
{
	/**
	 * @brief Reads every parameter of a function declarator
	 *
	 * The type is the source text from the start of the parameter up to its
	 * name, so `const std::string& name` gives type `const std::string&`.
	 * Unnamed parameters get an empty name and the text before any `=`.
	 *
	 * @param functionDeclarator  A `function_declarator` node
	 * @return Parameters in order, empty for `()`
	 */
	public static IReadOnlyList<Parameter> Read(Node functionDeclarator)
	{
		var list = functionDeclarator.Field("parameters");
		if (list is null) return [];

		var parameters = new List<Parameter>();
		foreach (var node in list.Children) {
			if (node.Type is not ("parameter_declaration" or "optional_parameter_declaration")) continue;

			var defaultValue = node.Field("default_value");
			var name = node.Field("declarator") is { } declarator ? FirstIdentifier(declarator) : null;

			parameters.Add(name is not null
				? new Parameter(name.Str(), node.Slice(node.StartIndex, name.StartIndex).Trim(), defaultValue?.Str().Trim())
				: new Parameter("", UnnamedType(node, defaultValue), defaultValue?.Str().Trim()));
		}
		return parameters;
	}

	/**
	 * @brief Type text of a parameter that has no name
	 * @param parameter     Parameter declaration
	 * @param defaultValue  Its default value node, or null
	 * @return The text before the default, without the `=`
	 */
	private static string UnnamedType(Node parameter, Node? defaultValue)
	{
		var end = defaultValue?.StartIndex ?? parameter.EndIndex;
		return parameter.Slice(parameter.StartIndex, end).Trim().TrimEnd('=').Trim();
	}

	/**
	 * @brief First `identifier` under a declarator, depth first: the parameter's name
	 * @param node  Declarator, possibly wrapped in pointer or reference declarators
	 * @return The name node, or null
	 */
	private static Node? FirstIdentifier(Node node)
	{
		if (node.Type == "identifier") return node;
		return node.Children.Select(FirstIdentifier).FirstOrDefault(found => found is not null);
	}
}

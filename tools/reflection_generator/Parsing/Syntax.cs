/**
 * @file Syntax.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Thin helpers over TreeSitter.DotNet and its C++ grammar
 * @ingroup tool_reflect
 */

using TreeSitter;

namespace ReflectionGenerator.Parsing;

// the only file that knows how tree-sitter is shaped
/**
 * @brief Parsing and tree navigation helpers, node kinds come from the tree-sitter-cpp grammar
 *
 * tree-sitter never fails on bad C++: it produces ERROR nodes and carries
 * on, so a header the compiler rejects can still yield nodes here. It also
 * doesn't run the preprocessor; macros the generator doesn't strip are read
 * as identifiers.
 *
 * @ingroup tool_reflect
 * @see https://tree-sitter.github.io/tree-sitter/
 */
internal static class Syntax
{
	private static readonly Language Cpp = new("cpp");

	/**
	 * @brief Parses C++ source into a syntax tree
	 * @param source  Source text
	 * @return The tree; dispose it when done, throws only if tree-sitter returns nothing at all
	 */
	public static Tree Parse(string source)
	{
		using var parser = new Parser(Cpp);
		return parser.Parse(source) ?? throw new GeneratorException("tree-sitter could not parse the source");
	}

	/**
	 * @brief Source text of a node
	 * @param node  Any node
	 * @return The text, or empty
	 */
	public static string Str(this Node node) => node.Text ?? "";

	/**
	 * @brief Named field child of a node (`name`, `body`, `type`, `declarator`...)
	 * @param node  Parent node
	 * @param name  Grammar field name
	 * @return The child, or null
	 */
	public static Node? Field(this Node node, string name) => node.GetChildForField(name);

	/**
	 * @brief Every node below this one, depth first, pre-order; recursive, so very deep trees cost stack
	 * @param node  Start node (not included)
	 * @return The descendants
	 */
	public static IEnumerable<Node> Descendants(this Node node)
	{
		foreach (var child in node.Children) {
			yield return child;
			foreach (var inner in child.Descendants()) {
				yield return inner;
			}
		}
	}

	/**
	 * @brief Descendants of one grammar kind
	 * @param node  Start node
	 * @param kind  Node type, e.g. `class_specifier`
	 * @return Matching descendants in pre-order
	 */
	public static IEnumerable<Node> DescendantsOfKind(this Node node, string kind) =>
		node.Descendants().Where(n => n.Type == kind);

	/**
	 * @brief Direct children of one grammar kind
	 * @param node  Parent node
	 * @param kind  Node type, e.g. `attribute_declaration`
	 * @return Matching children
	 */
	public static IEnumerable<Node> ChildrenOfKind(this Node node, string kind) =>
		node.Children.Where(n => n.Type == kind);

	/**
	 * @brief Source text between two offsets of the node's tree
	 * @param node   Any node of the tree
	 * @param start  Start index
	 * @param end    End index, exclusive
	 * @return The substring
	 */
	public static string Slice(this Node node, int start, int end) => node.Tree.Source[start..end];

	/**
	 * @brief Name of the closest enclosing `namespace` block
	 *
	 * Only the innermost block counts: `namespace game { namespace ai {`
	 * gives `ai`, while `namespace game::ai {` gives `game::ai`. Enclosing
	 * classes are ignored too. Use the second form for reflected types.
	 *
	 * @param node  Any node
	 * @return The namespace name as written, or null at global scope
	 */
	public static string? EnclosingNamespace(this Node node)
	{
		for (var parent = node.Parent; parent is not null; parent = parent.Parent) {
			if (parent.Type == "namespace_definition" && parent.Field("name") is { } name) {
				return name.Str();
			}
		}
		return null;
	}
}

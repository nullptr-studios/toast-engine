/**
 * @file DocReader.cs
 * @date 25 Dec 2026
 * @brief Finds the Doxygen comment and the position of a declaration
 * @ingroup tool_reflect
 */

using System.Text.RegularExpressions;
using ReflectionGenerator.Model;
using TreeSitter;

namespace ReflectionGenerator.Parsing;

internal static partial class DocReader
{
	/**
	 * @brief Documentation and position of a declaration
	 * @param declaration  Class specifier, field declaration or function definition
	 * @param identifier   Its name, which is where Go to Definition lands
	 * @return The origin
	 */
	public static Origin Read(Node declaration, Node identifier)
	{
		var source = identifier.Tree.Source;
		var start = identifier.StartIndex;
		var lineStart = start == 0 ? 0 : source.LastIndexOf('\n', start - 1) + 1;
		var line = source.AsSpan(0, start).Count('\n') + 1;

		var member = Outermost(declaration);
		var doc = VarBlock(member, identifier.Str()) ?? string.Join("\n\n", new[] { Above(member), After(member) }.Where(text => text.Length > 0));
		return new Origin(doc, line, start - lineStart);
	}

	/**
	 * @brief The node whose siblings are the comments: `struct X {} x;` wraps the specifier in a declaration
	 * @param declaration  Declaration node
	 * @return The node itself or the wrapper around it
	 */
	private static Node Outermost(Node declaration)
	{
		var node = declaration;
		while (node.Parent is { Type: "declaration" or "field_declaration" or "template_declaration" } parent) node = parent;
		return node;
	}

	/**
	 * @brief Text of the doc comments directly above a declaration
	 * @param member  Declaration node
	 * @return The text, empty when there's none
	 */
	private static string Above(Node member)
	{
		var comments = new List<Node>();
		for (var node = member.PreviousSibling; node is { Type: "comment" }; node = node.PreviousSibling) {
			var comment = node.Str();
			if (IsTrailing(comment)) break;
			if (IsDoc(comment)) comments.Insert(0, node);
		}
		return string.Join("\n\n", Blocks(comments).Where(block => !Detached().IsMatch(block)));
	}

	/**
	 * @brief Text of the `///<` comments after a declaration
	 * @param member  Declaration node
	 * @return The text, empty when there's none
	 */
	private static string After(Node member)
	{
		var comments = new List<Node>();
		var node = member.NextSibling;
		if (node is { Type: ";" }) node = node.NextSibling;
		for (; node is { Type: "comment" } && IsTrailing(node.Str()); node = node.NextSibling) comments.Add(node);
		return string.Join("\n\n", Blocks(comments));
	}

	/**
	 * @brief Text of an `@var name` block in the same body, the way to document the `y` of `f32 x, y;`
	 * @param member  Declaration node
	 * @param name    Member name
	 * @return The text after the `@var` line, or null when no block names the member
	 */
	private static string? VarBlock(Node member, string name)
	{
		foreach (var comment in member.Parent?.ChildrenOfKind("comment") ?? []) {
			var raw = comment.Str();
			if (!IsDoc(raw) || !raw.Contains("var ")) continue;

			var text = Clean(raw);
			var match = Var().Match(text);
			if (match.Success && match.Groups[1].Value == name) return text[match.Length..].Trim('\n');
		}
		return null;
	}

	/**
	 * @brief Joins runs of `///` lines without a blank one in between, a block comment is a block of its own
	 * @param comments  Doc comments in source order
	 * @return Clean text per block
	 */
	private static List<string> Blocks(IEnumerable<Node> comments)
	{
		var blocks = new List<string>();
		Node? previous = null;
		foreach (var node in comments) {
			var comment = node.Str();
			var isLine = comment.StartsWith("//", StringComparison.Ordinal);
			if (isLine && previous is not null && node.Slice(previous.EndIndex, node.StartIndex).Count(c => c == '\n') < 2) {
				blocks[^1] += "\n" + Clean(comment);
			} else {
				blocks.Add(Clean(comment));
			}
			previous = isLine ? node : null;
		}
		return blocks;
	}

	private static bool IsTrailing(string comment) => comment.Length > 3 && comment[3] == '<' && IsDoc(comment);

	/**
	 * @brief Tells a doc comment from a plain one; `////` and `/***` rulers are plain
	 * @param comment  Comment source text
	 * @return True for `///`, `//!`, `/**` and `/*!`
	 */
	private static bool IsDoc(string comment) =>
		comment.Length > 3 && comment[2] is var mark && (mark == '!' || (mark == comment[1] && comment[3] != mark && comment[3] != '/'))
		|| comment == "///";

	/**
	 * @brief Removes the comment markers and the leading `*` of every line
	 * @param comment  Doc comment source text
	 * @return The text with LF line endings, no blank lines at either end
	 */
	private static string Clean(string comment)
	{
		var text = comment.Replace("\r", "")[3..];
		if (text.StartsWith('<')) text = text[1..];
		if (comment[1] == '/') return text.StartsWith(' ') ? text[1..].TrimEnd() : text.TrimEnd();

		if (text.EndsWith("*/", StringComparison.Ordinal)) text = text[..^2];
		var lines = text.Split('\n');
		var rest = lines.Skip(1).Where(line => line.Trim().Length > 0).ToList();
		var starred = rest.All(line => line.TrimStart().StartsWith('*'));
		var indent = rest.Count == 0 ? 0 : rest.Min(line => line.Length - line.TrimStart().Length);
		for (var i = 0; i < lines.Length; i++) {
			var line = lines[i];
			if (i > 0 && !starred) line = line.Length > indent ? line[indent..] : "";
			if (i > 0 && starred) line = line.TrimStart().TrimStartText("*");
			if ((i == 0 || starred) && line.StartsWith(' ')) line = line[1..];
			lines[i] = line.TrimEnd();
		}
		return string.Join('\n', lines).Trim('\n');
	}

	/**
	 * @brief Source-generated regex for blocks that don't document the next declaration
	 * @return The compiled pattern
	 */
	[GeneratedRegex(@"^\s*[@\\](file|name|var|fn|class|struct|enum|def|typedef|namespace|defgroup|addtogroup|page|mainpage|dir|\{|\})(?!\w)")]
	private static partial Regex Detached();

	/**
	 * @brief Source-generated regex for the `@var type Class::name` line of a block
	 * @return The compiled pattern, group 1 is the bare name
	 */
	[GeneratedRegex(@"^\s*[@\\]var\s[^\n]*?(\w+)[ \t]*(?:\n|$)")]
	private static partial Regex Var();
}

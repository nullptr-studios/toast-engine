/**
 * @file LuaDoc.cs
 * @date 25 Dec 2026
 * @brief Turns Doxygen comments into the Markdown comments LuaLS shows on hover
 * @ingroup tool_reflect
 */

using System.Text;
using System.Text.RegularExpressions;

namespace ReflectionGenerator.Output;

internal sealed partial class LuaDoc
{
	private static readonly HashSet<string> LineCommands = [
		"ingroup", "addtogroup", "defgroup", "file", "api", "copydoc", "copybrief", "copydetails", "class", "struct", "fn", "var",
		"anchor", "relates", "related", "headerfile", "image", "snippet", "include", "cond", "endcond", "endhood", "callgraph",
		"callergraph", "hideinitializer", "showinitializer", "nosubgrouping", "public", "protected", "private", "endinternal",
		"tableofcontents",
	];

	private static readonly HashSet<string> ParagraphCommands = ["author", "authors", "date", "version", "copyright", "tparam", "todo", "test", "bug"];

	private static readonly Dictionary<string, string> Labels = new() {
		["note"] = "Note", ["warning"] = "Warning", ["attention"] = "Attention", ["important"] = "Important", ["remark"] = "Remark",
		["remarks"] = "Remark", ["pre"] = "Before", ["post"] = "After", ["invariant"] = "Invariant", ["deprecated"] = "Deprecated",
		["since"] = "Since", ["platform"] = "Platform", ["throws"] = "Throws", ["throw"] = "Throws", ["exception"] = "Throws",
	};

	private static readonly HashSet<string> HiddenBlocks = [
		"dot", "msc", "startuml", "mermaid", "htmlonly", "latexonly", "manonly", "rtfonly", "xmlonly", "docbookonly",
	];

	private readonly List<string> m_brief = [];
	private readonly List<string> m_body = [];
	private readonly List<(string Name, List<string> Text)> m_params = [];
	private readonly List<string> m_return = [];

	/**
	 * @brief Reads a comment
	 * @param text  Doxygen text without the comment markers
	 */
	public LuaDoc(string text) => Parse(text.Split('\n'));

	public string Return => OneLine(m_return);

	public string Brief => Description().TakeWhile(line => line.Length > 0).ToList() is { } lines ? string.Join(' ', lines) : "";

	/**
	 * @brief Text of `@param name` on one line
	 * @param name  Parameter name
	 * @return The text, empty when the comment doesn't describe it
	 */
	public string Param(string name) => OneLine(m_params.FirstOrDefault(p => p.Name == name).Text ?? []);

	/**
	 * @brief Brief and details as Markdown lines
	 * @return Lines without blank ones at either end or two in a row
	 */
	public IReadOnlyList<string> Description()
	{
		var lines = new List<string>();
		foreach (var line in m_brief.Append("").Concat(m_body)) {
			if (line.Length > 0 || (lines.Count > 0 && lines[^1].Length > 0)) lines.Add(line);
		}
		while (lines.Count > 0 && lines[^1].Length == 0) lines.RemoveAt(lines.Count - 1);
		return lines;
	}

	/**
	 * @brief The description, then every parameter as a list item, for what has no `---@param` lines
	 * @return Markdown lines
	 */
	public IReadOnlyList<string> DescriptionWithParams()
	{
		var lines = Description().ToList();
		if (m_params.Count > 0 && lines.Count > 0) lines.Add("");
		lines.AddRange(m_params.Select(p => $"- `{p.Name}`: {OneLine(p.Text)}"));
		return lines;
	}

	/**
	 * @brief Writes lines as `---` comments LuaLS can't take for anything else
	 *
	 * A line that starts with `@` would be an annotation, and one that starts
	 * with `|` another value for the type of the field above, blank lines in
	 * between or not. A Markdown table row works without its first `|`.
	 *
	 * @param lines  Markdown lines
	 * @return The comment, every line ended with LF; empty for no lines
	 */
	public static string Comment(IEnumerable<string> lines)
	{
		var text = new StringBuilder();
		var fenced = false;
		foreach (var line in lines) {
			var safe = line;
			var start = line.TrimStart();
			if (start.StartsWith("```", StringComparison.Ordinal)) {
				fenced = !fenced;
			} else if (start.StartsWith('@') || start.StartsWith('|')) {
				// nothing can be escaped inside a fence, a zero-width space is the one thing that doesn't show
				if (fenced) safe = "\u200B" + line;
				else if (start[0] == '@') safe = "\\" + start;
				else safe = start[1..].TrimStart() is var row && row.StartsWith('|') ? "&nbsp;" + row : row;
			}
			text.Append(safe.Length == 0 ? "---" : "--- " + safe).Append('\n');
		}
		return text.ToString();
	}

	/**
	 * @brief Text after the type of a `---@param` or `---@return`
	 *
	 * LuaLS reads the first word after a return type as the name of the value,
	 * and a symbol after any type as more of the type. A `#` stops both.
	 *
	 * @param text      The description
	 * @param isReturn  Whether it's for `---@return`
	 * @return The text with a space in front, or nothing
	 */
	public static string Tail(string text, bool isReturn = false)
	{
		if (text.Length == 0) return "";
		return isReturn || !(char.IsLetterOrDigit(text[0]) || text[0] == '`') ? " # " + text : " " + text;
	}

	private static string OneLine(IEnumerable<string> lines) => string.Join(' ', lines.Select(l => l.Trim()).Where(l => l.Length > 0));

	/**
	 * @brief Sorts the lines into brief, details, parameters and return value
	 * @param lines  Lines of the comment
	 */
	private void Parse(string[] lines)
	{
		var current = m_body;
		List<string> dropped = [];

		for (var i = 0; i < lines.Length; i++) {
			var line = lines[i];

			if (line.TrimStart().StartsWith("```", StringComparison.Ordinal)) {
				current = m_body;
				m_body.Add(line);
				while (++i < lines.Length && !lines[i].TrimStart().StartsWith("```", StringComparison.Ordinal)) m_body.Add(lines[i]);
				m_body.Add("```");
				continue;
			}

			// a blank line ends the paragraph of whatever command was open
			if (line.Trim().Length == 0) {
				current = m_body;
				m_body.Add("");
				continue;
			}

			var match = Block().Match(line);
			if (!match.Success) {
				current.Add(Inline(line));
				continue;
			}

			var command = match.Groups["name"].Value;
			var option = match.Groups["option"].Value.Trim('{', '}', '[', ']');
			var rest = match.Groups["rest"].Value.Trim();

			if (command is "code" or "verbatim") {
				current = m_body;
				var language = command == "verbatim" || option == ".unparsed" ? "" : option.Length > 1 ? option.TrimStart('.') : "cpp";
				m_body.Add("");
				m_body.Add("```" + language);
				while (++i < lines.Length && !IsEnd(lines[i], command)) m_body.Add(lines[i]);
				m_body.Add("```");
				m_body.Add("");
			} else if (HiddenBlocks.Contains(command)) {
				while (++i < lines.Length && !IsEnd(lines[i], command)) { }
			} else if (command == "internal") {
				return;
			} else if (command is "brief" or "short") {
				current = m_brief;
				Add(current, rest);
			} else if (command == "param") {
				var parts = rest.Split((char[]?)null, 2, StringSplitOptions.RemoveEmptyEntries);
				current = [];
				Add(current, parts.ElementAtOrDefault(1) ?? "");
				foreach (var name in (parts.ElementAtOrDefault(0) ?? "").Split(',', StringSplitOptions.RemoveEmptyEntries)) m_params.Add((name, current));
			} else if (command is "return" or "returns" or "result") {
				current = m_return;
				Add(current, rest);
			} else if (command is "retval" or "li" or "arg") {
				current = m_body;
				var parts = rest.Split((char[]?)null, 2, StringSplitOptions.RemoveEmptyEntries);
				m_body.Add(command == "retval" ? $"- `{parts.ElementAtOrDefault(0)}`: {Inline(parts.ElementAtOrDefault(1) ?? "")}" : "- " + Inline(rest));
			} else if (command is "see" or "sa") {
				// a page or a C++ name leads nowhere from Lua, a link does
				current = rest.Contains("://") ? m_body : dropped;
				if (current == m_body) m_body.Add("");
				Add(current, "See " + rest);
			} else if (command is "threadsafe" or "mainthread") {
				current = m_body;
				m_body.Add("");
				m_body.Add(command == "threadsafe" ? "*Thread-safe.*" : "*Main thread only.*");
				m_body.Add("");
				Add(current, rest);
			} else if (command is "par" or "section" or "subsection" or "paragraph" or "hood") {
				current = m_body;
				var title = command switch { "hood" => "Under the hood", "par" => rest, _ => rest[(rest.IndexOf(' ') + 1)..] };
				m_body.Add("");
				if (title.Length > 0) m_body.Add($"**{Inline(title)}**");
				m_body.Add("");
			} else if (command == "details") {
				current = m_body;
				m_body.Add("");
				Add(current, rest);
			} else if (Labels.TryGetValue(command, out var label)) {
				current = m_body;
				m_body.Add("");
				m_body.Add($"**{label}:** {Inline(command is "since" or "platform" && option.Length > 0 ? option : rest)}".TrimEnd());
			} else if (LineCommands.Contains(command)) {
				current = m_body;
			} else if (ParagraphCommands.Contains(command)) {
				current = dropped;
			} else {
				// a word command (`@p x is...`) or no command at all
				current.Add(Inline(line));
			}
		}
	}

	private static void Add(List<string> section, string text)
	{
		if (text.Length > 0) section.Add(Inline(text));
	}

	private static bool IsEnd(string line, string command) =>
		line.TrimStart().TrimStart('@', '\\') is var word && word.StartsWith(command == "startuml" ? "enduml" : "end" + command, StringComparison.Ordinal);

	/**
	 * @brief Turns the commands inside a line into Markdown, code spans stay as they are
	 * @param line  Line of the comment
	 * @return Markdown
	 */
	private static string Inline(string line)
	{
		var text = new StringBuilder();
		var last = 0;
		foreach (Match span in CodeSpan().Matches(line)) {
			text.Append(Words(line[last..span.Index])).Append(span.Value);
			last = span.Index + span.Length;
		}
		return text.Append(Words(line[last..])).ToString().TrimEnd();
	}

	private static string Words(string text)
	{
		text = Reference().Replace(text, m => m.Groups["text"].Success ? m.Groups["text"].Value : $"`{m.Groups["name"].Value}`");
		text = Link().Replace(text, m => m.Groups["text"].Value);
		text = Word().Replace(text, m => m.Groups["command"].Value switch {
			"b" => $"**{m.Groups["word"].Value}**",
			"a" or "e" or "em" => $"*{m.Groups["word"].Value}*",
			_ => $"`{m.Groups["word"].Value}`",
		});
		text = HtmlCode().Replace(text, "`$1`");
		text = text.Replace("@threadsafe", "*thread-safe*").Replace("@mainthread", "*main thread only*").Replace("@@", "@").Replace("\\@", "@");

		// `Box<Node>` would be an HTML tag to Markdown and vanish. The commands above made code spans of their own
		var result = new StringBuilder();
		var last = 0;
		foreach (Match span in CodeSpan().Matches(text)) {
			result.Append(Plain(text[last..span.Index])).Append(span.Value);
			last = span.Index + span.Length;
		}
		return result.Append(Plain(text[last..])).ToString();
	}

	private static string Plain(string text) => MemberLink().Replace(Unlinked().Replace(TemplateOrTag().Replace(text, m => m.Groups["type"].Success ? $"`{m.Value}`" : "\\<"), "$1"), "`$1`");

	/** @brief A command that opens a block or a paragraph @return The compiled pattern */
	[GeneratedRegex(@"^\s*[@\\](?<name>[a-z]+)(?<option>\{[^}]*\}|\[[^\]]*\])?(?=\s|$)(?<rest>.*)$")]
	private static partial Regex Block();

	/** @brief Code between backticks @return The compiled pattern */
	[GeneratedRegex(@"(`+)[^`]+\1")]
	private static partial Regex CodeSpan();

	/** @brief `@ref name "text"` @return The compiled pattern */
	[GeneratedRegex(@"[@\\]ref\s+(?<name>[\w:.~\-]*\w(?:\([^)\s]*\))?)(?:\s+""(?<text>[^""]*)"")?")]
	private static partial Regex Reference();

	/** @brief `@link name text@endlink` @return The compiled pattern */
	[GeneratedRegex(@"[@\\]link\s+\S+\s+(?<text>.*?)\s*[@\\]endlink")]
	private static partial Regex Link();

	/** @brief `@c`, `@p`, `@b` and the like with their word @return The compiled pattern */
	[GeneratedRegex(@"(?<!\w)[@\\](?<command>c|p|a|e|em|b)\s+(?<word>[\w:.~\-/#]*\w(?:<\S*>)?(?:\([^)\s]*\))?|[^\s`]+)")]
	private static partial Regex Word();

	/** @brief `<tt>x</tt>` and `<code>x</code>` @return The compiled pattern */
	[GeneratedRegex(@"<(?:tt|code)>([^<`]*)</(?:tt|code)>")]
	private static partial Regex HtmlCode();

	/** @brief A C++ template type, or a `<` that isn't one of the tags and links Markdown should see @return The compiled pattern */
	[GeneratedRegex(@"(?<type>\b[A-Za-z_][\w:]*<[\w:][\w:,&* <]*>+)|<(?=[A-Za-z_])(?!(?:b|i|em|strong|br|sub|sup|kbd|p|ul|ol|li)\b|https?:)")]
	private static partial Regex TemplateOrTag();

	/** @brief `#member`, a link to a member; colors like `#ff8800` aren't @return The compiled pattern */
	[GeneratedRegex(@"(?<![\w#&])#(?![0-9a-fA-F]+\b)([a-z_]\w+(?:\(\))?)")]
	private static partial Regex MemberLink();

	/** @brief The `%` that keeps Doxygen from linking a word @return The compiled pattern */
	[GeneratedRegex(@"(?<![\w%])%([A-Za-z_])")]
	private static partial Regex Unlinked();
}

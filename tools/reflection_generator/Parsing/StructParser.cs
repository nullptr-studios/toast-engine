/**
 * @file StructParser.cs
 * @author Xein
 * @date 27 Nov 2026
 * @brief Reads `[[ToastStruct]]` value types and `[[ToastAsset(...)]]` asset classes
 * @ingroup tool_reflect
 */

using ReflectionGenerator.Model;
using ReflectionGenerator.Rules;
using TreeSitter;

namespace ReflectionGenerator.Parsing;

/**
 * @brief Parser for Lua value structs and asset types
 *
 * From the dummy game, which exercises both:
 * @code
 * struct [[ToastStruct]] Score {
 *     i32 points = 0;
 *     f32 multiplier = 1.0F;
 * };
 *
 * class [[ToastAsset(Extension(".tnote"), Name("Note"), Icon("sticky-note"), Category("Dummy"))]] DUMMY_API Note
 *     : public assets::Asset {
 * public:
 *     struct [[ToastStruct]] ImportSettings { bool uppercase = false; };
 *     static auto load(std::vector<u8> bytes) -> std::unique_ptr<Note>;
 *     void reload(std::vector<u8> bytes);
 *     static auto create() -> std::vector<u8>;
 *     static auto import(assets::ImportContext& ctx, const ImportSettings& settings) -> assets::ImportResult;
 * };
 * @endcode
 *
 * @ingroup tool_reflect
 */
internal static class StructParser
{
	/**
	 * @brief Finds every `[[ToastStruct]]` class or struct in a header, nested ones included
	 * @param source      Header text with export macros stripped
	 * @param sourceFile  Include path recorded on each struct
	 * @return The structs in source order
	 */
	public static IReadOnlyList<StructType> ParseStructs(string source, string sourceFile)
	{
		using var tree = Syntax.Parse(source);
		return Classes(tree.RootNode)
			.Where(cls => AttributeReader.Read(cls).Has("ToastStruct"))
			.Select(cls => ReadStruct(cls, sourceFile))
			.OfType<StructType>()
			.ToList();
	}

	/**
	 * @brief Finds every `[[ToastAsset(...)]]` class in a header
	 *
	 * The options inside `ToastAsset(...)` become ordinary attributes next to
	 * any others on the class. A nested struct named exactly `ImportSettings`
	 * becomes the importer settings; its fields are filled from the editor's
	 * import JSON by name.
	 *
	 * @param source      Header text with export macros stripped
	 * @param sourceFile  Include path recorded on each asset type
	 * @return The asset types in source order
	 */
	public static IReadOnlyList<AssetType> ParseAssets(string source, string sourceFile)
	{
		using var tree = Syntax.Parse(source);
		var assets = new List<AssetType>();
		// For each marked class: flatten the ToastAsset(...) options into the
		// attribute list, look for a nested ImportSettings (the last one wins
		// if, oddly, there are several), and note which hook functions exist.
		foreach (var cls in Classes(tree.RootNode)) {
			var attributes = AttributeReader.Read(cls);
			if (!attributes.Has("ToastAsset")) continue;
			var name = cls.Field("name")?.Str();
			if (name is null) continue;

			var merged = attributes.Without("ToastAsset").Concat(ReadNested(cls)).ToList();

			StructType? settings = null;
			foreach (var nested in Classes(cls).Where(n => n.Id != cls.Id)) {
				if (nested.Field("name")?.Str() == "ImportSettings") {
					settings = ReadStruct(nested, sourceFile, includeAll: true);
				}
			}

			assets.Add(new AssetType(
				name,
				cls.EnclosingNamespace(),
				new AttributeList(merged),
				ReadMembers(cls),
				settings,
				sourceFile));
		}
		return assets;
	}

	/**
	 * @brief Every class or struct with a body below @p root, at any depth; @p root itself isn't included
	 * @param root  Tree or class node to search
	 * @return Class and struct specifiers that have a body
	 */
	private static IEnumerable<Node> Classes(Node root) =>
		root.Descendants().Where(n => n.Type is "class_specifier" or "struct_specifier" && n.Field("body") is not null);

	/**
	 * @brief Reads a struct's data members
	 *
	 * Takes every direct non-static data member, attribute or not. Skips
	 * methods, static members and nested type definitions. `[[Reflect]]` on
	 * a member is allowed and stripped, but other attributes are kept.
	 *
	 * @param cls         Class or struct specifier
	 * @param sourceFile  Include path of the header
	 * @param includeAll  Unused: the body discards it, and every caller gets every member either way
	 * @return The struct, or null for an anonymous one
	 */
	private static StructType? ReadStruct(Node cls, string sourceFile, bool includeAll = false)
	{
		var name = cls.Field("name")?.Str();
		if (name is null) return null;
		var attributes = AttributeReader.Read(cls);

		var fields = new List<Field>();
		var body = cls.Field("body");
		if (body is null) return null;
		foreach (var declaration in body.ChildrenOfKind("field_declaration")) {
			// methods and static members are not data
			if (declaration.Children.Any(c => c.Type == "storage_class_specifier" && c.Str() == "static")) continue;
			if (declaration.DescendantsOfKind("function_declarator").Any()) continue;
			if (declaration.Field("type")?.Type is "struct_specifier" or "class_specifier" or "enum_specifier") continue;

			// Unwrap pointer/reference/array declarators down to the name. Only
			// the first declarator is read, so `int a, b;` yields just `a`.
			// The `*` of a pointer lives on the declarator, so `int* p` is
			// recorded with type `int` in the JSON; keep structs to plain values.
			var identifier = declaration.Field("declarator");
			while (identifier is not null && identifier.Type != "field_identifier") {
				identifier = identifier.Field("declarator");
			}
			if (identifier is null) continue;

			var fieldAttributes = AttributeReader.Read(declaration);
			var typeName = declaration.Field("type")?.Str().Trim() ?? "";
			fields.Add(new Field(
				identifier.Str(),
				typeName,
				FieldKinds.Infer(typeName),
				typeName.Contains("vector<"),
				fieldAttributes.Without("Reflect"),
				declaration.Field("default_value")?.Str().Trim()) { Origin = DocReader.Read(declaration, identifier) });
		}

		_ = includeAll;
		return new StructType(name, Scope(cls), attributes.Without("ToastStruct"), fields, sourceFile) {
			Origin = DocReader.Read(cls, cls.Field("name")!),
		};
	}

	/**
	 * @brief Full scope of a nested type: every enclosing namespace and class, outermost first
	 *
	 * Unlike Syntax.EnclosingNamespace(), this keeps every level, so a
	 * nested `ImportSettings` in `dummy::Note` gets scope `dummy::Note`.
	 *
	 * @param node  Class or struct specifier
	 * @return The scope joined with `::`, or null at global scope
	 */
	private static string? Scope(Node node)
	{
		var parts = new List<string>();
		for (var parent = node.Parent; parent is not null; parent = parent.Parent) {
			if (parent.Type is "class_specifier" or "struct_specifier" && parent.Field("name") is { } cls) {
				parts.Insert(0, cls.Str());
			} else if (parent.Type == "namespace_definition" && parent.Field("name") is { } ns) {
				parts.Insert(0, ns.Str());
			}
		}
		return parts.Count == 0 ? null : string.Join("::", parts);
	}

	/**
	 * @brief Reads the options inside `ToastAsset(...)` as attributes
	 *
	 * tree-sitter parses the argument list as expressions: `Loader(raw)` is a
	 * call (name plus unquoted arguments) and `Creatable` a bare identifier.
	 * Anything else, like a string literal on its own, is dropped.
	 *
	 * @param cls  Asset class specifier
	 * @return One attribute per option, in source order
	 */
	private static IEnumerable<CppAttribute> ReadNested(Node cls)
	{
		foreach (var list in cls.ChildrenOfKind("attribute_declaration")) {
			foreach (var attribute in list.ChildrenOfKind("attribute")) {
				if (attribute.Field("name")?.Str() != "ToastAsset") continue;
				var args = attribute.Field("name")?.NextNamedSibling;
				if (args is null) continue;
				foreach (var call in args.NamedChildren) {
					if (call.Type == "call_expression") {
						var fn = call.Field("function")?.Str() ?? "";
						var callArgs = call.Field("arguments")?.NamedChildren.Select(a => Unquote(a.Str())).ToList() ?? [];
						yield return new CppAttribute(fn, callArgs);
					} else if (call.Type == "identifier") {
						yield return new CppAttribute(call.Str(), []);
					}
				}
			}
		}
	}

	/**
	 * @brief Checks which asset hooks the class declares, by name only
	 *
	 * Signatures aren't checked here; a hook with the wrong signature fails
	 * to compile in the generated registration instead.
	 *
	 * @param cls  Asset class specifier
	 * @return Which of `load`, `reload`, `create`, `import` and `thumbnail` exist
	 */
	private static AssetMembers ReadMembers(Node cls)
	{
		var names = new HashSet<string>();
		var body = cls.Field("body");
		if (body is null) return new AssetMembers(false, false, false, false, false);
		foreach (var declarator in body.DescendantsOfKind("function_declarator")) {
			var name = declarator.Field("declarator");
			if (name is null) continue;
			names.Add(name.Str());
		}
		return new AssetMembers(
			names.Contains("load"),
			names.Contains("reload"),
			names.Contains("create"),
			names.Contains("import"),
			names.Contains("thumbnail"));
	}

	/**
	 * @brief Strips one pair of matching quotes; same as AttributeReader's private helper
	 * @param argument  Argument source text
	 * @return The unquoted text
	 */
	private static string Unquote(string argument)
	{
		var text = argument.Trim();
		var quoted = text.Length >= 2 && text[0] == text[^1] && text[0] is '"' or '\'';
		return quoted ? text[1..^1] : text;
	}
}

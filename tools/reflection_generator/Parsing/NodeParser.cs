/**
 * @file NodeParser.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Reads `[[ToastNode]]` classes: parent, `[[Reflect]]` fields and methods, signals and tick functions
 * @ingroup tool_reflect
 */

using ReflectionGenerator.Model;
using ReflectionGenerator.Rules;
using TreeSitter;

namespace ReflectionGenerator.Parsing;

/**
 * @brief Parser for node classes
 *
 * What a node header looks like to the generator:
 * @code
 * class [[ToastNode, Icon("Timer")]] GAME_API Spinner : public toast::Node3D {
 * public:
 *     [[Reflect, Name("Speed"), Unit("°/s"), Range(0.0, 720.0)]]
 *     f32 speed = 90.0F;
 *
 *     [[Reflect, Button("Reset")]]
 *     void reset();
 *
 *     toast::signals::Signal<f32> turned;    // signals need no attribute
 *
 *     void tick();                  // found by name, no attribute
 * };
 * @endcode
 *
 * Only `class` is recognized: `struct [[ToastNode]]` is ignored. Members
 * are found at any depth inside the class body, access level doesn't
 * matter (private members are reached through the generated accessors),
 * and the first base class is taken as the parent.
 *
 * @ingroup tool_reflect
 * @see @ref manual_reflection
 */
internal static class NodeParser
{
	/**
	 * @brief Finds every `[[ToastNode]]` class in one header
	 * @param source      Header text with export macros stripped
	 * @param sourceFile  Include path recorded on each node
	 * @return The nodes in source order, not yet validated
	 */
	public static IReadOnlyList<NodeType> Parse(string source, string sourceFile)
	{
		using var tree = Syntax.Parse(source);
		return tree.RootNode.DescendantsOfKind("class_specifier")
			.Select(cls => ReadClass(cls, sourceFile))
			.OfType<NodeType>()
			.ToList();
	}

	/**
	 * @brief Reads one class if it carries `ToastNode`
	 * @param cls         Class specifier
	 * @param sourceFile  Include path of the header
	 * @return The node, or null for an anonymous or unmarked class
	 */
	private static NodeType? ReadClass(Node cls, string sourceFile)
	{
		var name = cls.Field("name")?.Str();
		if (name is null) return null;

		var attributes = AttributeReader.Read(cls);
		if (!attributes.Has("ToastNode")) return null;

		return new NodeType(
			name,
			cls.EnclosingNamespace(),
			ReadParent(cls),
			attributes.Without("ToastNode"),
			ReadTickFunctions(cls),
			ReadMethods(cls),
			ReadFields(cls),
			ReadSignals(cls),
			sourceFile) { Origin = DocReader.Read(cls, cls.Field("name")!) };
	}

	/**
	 * @brief Reads the first base class, plain or qualified
	 *
	 * A templated base (`Base<T>`) isn't recognized and the node ends up
	 * with no parent. Later bases (mixins, interfaces) are ignored.
	 *
	 * @param cls  Class specifier
	 * @return The parent as written, or null
	 */
	private static ParentRef? ReadParent(Node cls)
	{
		foreach (var clause in cls.ChildrenOfKind("base_class_clause")) {
			foreach (var inner in clause.Children) {
				if (inner.Type == "type_identifier") return new ParentRef(inner.Str(), null);
				if (inner.Type != "qualified_identifier") continue;

				var full = inner.Str();
				var cut = full.LastIndexOf("::", StringComparison.Ordinal);
				return cut < 0 ? new ParentRef(full, null) : new ParentRef(full[(cut + 2)..], full[..cut]);
			}
		}
		return null;
	}

	/**
	 * @brief Lifecycle methods the class declares (`tick`, `init`, `fixedTick`...), matched by name
	 *
	 * Inherited ones don't count: a node gets a tick flag only for methods
	 * it declares itself. The parameter list isn't checked, but the generated
	 * code calls them with no arguments, so `void tick(f64 dt)` won't compile.
	 *
	 * @param cls  Class specifier
	 * @return Method names from Rules.TickFunctions.All, each once
	 */
	private static IReadOnlyList<string> ReadTickFunctions(Node cls)
	{
		var found = new List<string>();
		foreach (var identifier in cls.DescendantsOfKind("field_identifier")) {
			var name = identifier.Str();
			if (identifier.Parent?.Type == "function_declarator" && TickFunctions.IsTickFunction(name) && !found.Contains(name)) {
				found.Add(name);
			}
		}
		return found;
	}

	/**
	 * @brief Reads `[[Reflect]]` data members, signal members are left to ReadSignals()
	 * @param cls  Class specifier
	 * @return Fields in declaration order
	 */
	private static IReadOnlyList<Field> ReadFields(Node cls)
	{
		var fields = new List<Field>();
		foreach (var (declaration, identifier) in MemberDeclarations(cls)) {
			var attributes = AttributeReader.Read(declaration);
			if (!attributes.Has("Reflect")) continue;

			var typeName = TypeText(declaration);
			if (typeName.Contains("Signal<")) continue;

			fields.Add(new Field(
				identifier.Str(),
				typeName,
				FieldKinds.Infer(typeName),
				typeName.Contains("vector<"),
				attributes.Without("Reflect"),
				declaration.Field("default_value")?.Str().Trim()) { Origin = DocReader.Read(declaration, identifier) });
		}
		return fields;
	}

	/**
	 * @brief Reads every member whose type contains `Signal<`, with or without `[[Reflect]]`
	 * @param cls  Class specifier
	 * @return Signals in declaration order
	 */
	private static IReadOnlyList<Signal> ReadSignals(Node cls)
	{
		var signals = new List<Signal>();
		foreach (var (declaration, identifier) in MemberDeclarations(cls)) {
			var typeName = TypeText(declaration);
			if (!typeName.Contains("Signal<")) continue;

			signals.Add(new Signal(identifier.Str(), typeName, TemplateArgs.Split(typeName), AttributeReader.Read(declaration)) {
				Origin = DocReader.Read(declaration, identifier),
			});
		}
		return signals;
	}

	// nested struct definitions own their fields so they are skipped
	/**
	 * @fn MemberDeclarations(Node cls)
	 * @brief Every data member declaration in the class, with its name node
	 *
	 * Searches the whole subtree, so members of a nested class or enum body
	 * can leak in; only an inline `struct { ... } x;` is filtered out.
	 *
	 * @param cls  Class specifier
	 * @return Pairs of field declaration and field identifier
	 */
	private static IEnumerable<(Node Declaration, Node Identifier)> MemberDeclarations(Node cls)
	{
		foreach (var identifier in cls.DescendantsOfKind("field_identifier")) {
			var declaration = identifier.Parent;
			if (declaration?.Type != "field_declaration") continue;
			if (declaration.Field("type")?.Type == "struct_specifier") continue;
			yield return (declaration, identifier);
		}
	}

	/**
	 * @brief Type of a declaration as source text, trimmed
	 * @param declaration  Field declaration
	 * @return The type text, empty if there's none
	 */
	private static string TypeText(Node declaration) => declaration.Field("type")?.Str().Trim() ?? "";

	/**
	 * @brief Reads `[[Reflect]]` member functions, declared or defined inline
	 *
	 * Overloads collapse: the first declaration with a given name wins and
	 * the rest are skipped without a warning.
	 *
	 * @param cls  Class specifier
	 * @return Methods in declaration order
	 */
	private static IReadOnlyList<Method> ReadMethods(Node cls)
	{
		var methods = new List<Method>();
		foreach (var declarator in cls.DescendantsOfKind("function_declarator")) {
			var name = declarator.Field("declarator");
			if (name?.Type != "field_identifier") continue;

			var declaration = EnclosingDeclaration(declarator);
			if (declaration is null) continue;

			var attributes = AttributeReader.Read(declaration);
			if (!attributes.Has("Reflect")) continue;
			if (methods.Any(m => m.Name == name.Str())) continue;

			methods.Add(new Method(
				name.Str(),
				ReturnType(declaration, declarator),
				ParameterReader.Read(declarator),
				IsConst(declarator),
				attributes.Without("Reflect")) { Origin = DocReader.Read(declaration, name) });
		}
		return methods;
	}

	/**
	 * @brief Walks up from a function declarator to the declaration that holds its attributes and return type
	 * @param declarator  Function declarator
	 * @return The field declaration, function definition or declaration, or null
	 */
	private static Node? EnclosingDeclaration(Node declarator)
	{
		for (var parent = declarator.Parent; parent is not null; parent = parent.Parent) {
			if (parent.Type is "field_declaration" or "function_definition" or "declaration") return parent;
		}
		return null;
	}

	/**
	 * @brief Return type text, including the trailing type of `auto f() -> T` and any `*` or `&`
	 * @param declaration  Enclosing declaration
	 * @param declarator   Function declarator
	 * @return The return type as source text
	 */
	private static string ReturnType(Node declaration, Node declarator)
	{
		var type = declaration.Field("type")?.Str().Trim() ?? "";

		if (type == "auto") {
			var trailing = declarator.ChildrenOfKind("trailing_return_type").FirstOrDefault()?.NamedChildren.FirstOrDefault();
			if (trailing is not null) return trailing.Str().Trim();
		}

		// pointers and references live on the declarator and not on the type
		var suffix = "";
		for (var current = declaration.Field("declarator"); current is not null && current.Id != declarator.Id; current = current.Field("declarator")) {
			if (current.Type == "pointer_declarator") suffix += "*";
			if (current.Type == "reference_declarator") suffix += "&";
		}
		return type + suffix;
	}

	/**
	 * @brief Tells whether a member function is `const`
	 * @param declarator  Function declarator
	 * @return True when a `const` qualifier follows the parameter list
	 */
	private static bool IsConst(Node declarator) =>
		declarator.ChildrenOfKind("type_qualifier").Any(q => q.Str().Trim() == "const");
}

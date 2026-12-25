/**
 * @file EventParser.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Finds event structs (`struct Hit : Event<Hit> { ... };`) and works out how Lua can use them
 * @ingroup tool_reflect
 */

using ReflectionGenerator.Model;
using ReflectionGenerator.Rules;
using TreeSitter;

namespace ReflectionGenerator.Parsing;

/**
 * @brief Parser for event types; no attribute is needed: deriving from `Event<Self>` is enough
 *
 * @code
 * struct PlayerDied : event::Event<PlayerDied> {
 *     PlayerDied(toast::Box<toast::Node> who, int lives) : who(who), lives(lives) { }
 *     toast::Box<toast::Node> who;
 *     int lives;
 * };
 * @endcode
 *
 * That event is sendable from Lua because every field has a Lua type and
 * the constructor takes the fields in order.
 *
 * @ingroup tool_reflect
 */
internal static class EventParser
{
	/**
	 * @brief Finds every event struct or class in one header
	 * @param source      Header text with export macros stripped
	 * @param sourceFile  Include path recorded on each event
	 * @return The events, including unsupported ones (they carry a SkipReason)
	 */
	public static IReadOnlyList<EventType> Parse(string source, string sourceFile)
	{
		using var tree = Syntax.Parse(source);
		var root = tree.RootNode;
		// Enums declared anywhere in this header count as integers in Lua.
		// Enums from other headers don't, so a field of such a type makes the
		// event unsupported; declare the enum next to the event if that bites.
		var enumNames = EnumNames(root);

		// Every class or struct at any depth is a candidate; the base clause
		// decides. Lua support is all-or-nothing per event: one field without
		// a Lua type makes it unsupported (kept in the JSON, skipped in the
		// registration). Sendable additionally needs a usable constructor and
		// every field readable, since Lua builds the event from a table.
		var events = new List<EventType>();
		foreach (var node in root.Descendants().Where(n => n.Type is "class_specifier" or "struct_specifier")) {
			var name = node.Field("name")?.Str();
			if (name is null || !InheritsEvent(node, name)) continue;

			var fields = ReadFields(node, enumNames);
			var constructorCompatible = ConstructorMatches(node, name, fields);
			var unsupported = fields.FirstOrDefault(f => f.LuaType is null);
			var skipReason = unsupported is null ? null : $"field '{unsupported.Name}' has unsupported type '{unsupported.TypeName}'";

			events.Add(new EventType(
				name,
				node.EnclosingNamespace(),
				fields,
				sourceFile,
				constructorCompatible,
				Supported: skipReason is null,
				Sendable: skipReason is null && constructorCompatible && fields.All(f => f.Readable),
				skipReason) { Origin = DocReader.Read(node, node.Field("name")!) });
		}
		return events;
	}

	// matches Event<Name> and ns::Event<Name> but not Event<SomethingElse>
	/**
	 * @brief Tells whether a class derives from `Event<ItsOwnName>`
	 *
	 * Works on the base clause text with whitespace and access keywords
	 * removed, so `public toast::Event< Hit >` matches too.
	 *
	 * @param node  Class or struct specifier
	 * @param name  The class's own name
	 * @return True for a CRTP event base
	 */
	private static bool InheritsEvent(Node node, string name)
	{
		var needle = $"Event<{name}>";
		string[] accessWords = ["public", "protected", "private", "virtual"];

		foreach (var clause in node.ChildrenOfKind("base_class_clause")) {
			var bases = clause.Str().TrimStart().TrimStart(':').Split(',');
			foreach (var baseClass in bases) {
				var words = baseClass.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries).Where(w => !accessWords.Contains(w));
				var compact = string.Concat(words);
				if (compact == needle || compact.EndsWith("::" + needle, StringComparison.Ordinal)) return true;
			}
		}
		return false;
	}

	/**
	 * @brief Names of the enums defined (with a body) in this header
	 * @param root  Syntax tree root
	 * @return Unqualified enum names
	 */
	private static List<string> EnumNames(Node root) => root.DescendantsOfKind("enum_specifier")
		.Where(e => e.Field("name") is { Type: "type_identifier" } && e.Field("body") is not null)
		.Select(e => e.Field("name")!.Str())
		.ToList();

	/**
	 * @brief Reads the public data members of an event
	 *
	 * Tracks `public:` / `private:` labels, starting public for a struct and
	 * private for a class. Nested type definitions and members whose type
	 * mentions `Event<` are skipped. `int *a, &b;` gives two fields with
	 * their own `*` and `&`.
	 *
	 * @param node       Event class or struct
	 * @param enumNames  Enums of this header, mapped to `integer`
	 * @return Fields in declaration order
	 */
	private static IReadOnlyList<EventField> ReadFields(Node node, IReadOnlyCollection<string> enumNames)
	{
		var body = node.Field("body");
		if (body is null) return [];

		var fields = new List<EventField>();
		var isPublic = node.Type == "struct_specifier";

		foreach (var member in body.NamedChildren) {
			if (member.Type == "access_specifier") {
				isPublic = member.Str().TrimStart().StartsWith("public", StringComparison.Ordinal);
				continue;
			}
			if (!isPublic || member.Type != "field_declaration") continue;

			var type = member.Field("type");
			if (type is null || type.Type is "struct_specifier" or "class_specifier" or "enum_specifier") continue;

			var typeName = type.Str().Trim();
			if (typeName.Contains("Event<")) continue;

			foreach (var identifier in FieldIdentifiers(member)) {
				var declared = typeName + IndirectionSuffix(identifier, member);
				var lua = LuaTypes.ForEventField(declared, enumNames);
				fields.Add(new EventField(identifier.Str(), declared, lua?.Lua, lua?.Readable ?? false) { Origin = DocReader.Read(member, identifier) });
			}
		}
		return fields;
	}

	// int *a, &b declares different types from one type node
	/**
	 * @brief The `*` and `&` between a declarator name and its declaration
	 * @param identifier   Field identifier
	 * @param declaration  Enclosing field declaration
	 * @return The suffix to append to the type, e.g. `*`
	 */
	private static string IndirectionSuffix(Node identifier, Node declaration)
	{
		var suffix = "";
		for (var parent = identifier.Parent; parent is not null && parent.Id != declaration.Id; parent = parent.Parent) {
			if (parent.Type == "pointer_declarator") suffix += "*";
			if (parent.Type == "reference_declarator") suffix += "&";
		}
		return suffix;
	}

	/**
	 * @brief Every field name declared under a node, depth first
	 * @param node  A field declaration or part of one
	 * @return The `field_identifier` nodes
	 */
	private static IEnumerable<Node> FieldIdentifiers(Node node)
	{
		if (node.Type == "field_identifier") {
			yield return node;
			yield break;
		}
		foreach (var child in node.NamedChildren) {
			foreach (var identifier in FieldIdentifiers(child)) {
				yield return identifier;
			}
		}
	}

	// the lua side builds the event by calling this constructor with every field in order
	/**
	 * @brief Tells whether Lua can construct the event
	 *
	 * True when there are no fields, no user constructor (aggregate init), a
	 * default constructor, or a constructor whose parameter types match the
	 * fields in order (ignoring `const`, `&` and spacing).
	 *
	 * @param node    Event class or struct
	 * @param name    Its name, which is how constructors are recognized
	 * @param fields  Its public fields
	 * @return True if a matching way to build it exists
	 */
	private static bool ConstructorMatches(Node node, string name, IReadOnlyList<EventField> fields)
	{
		if (fields.Count == 0) return true;

		var hasConstructor = false;
		foreach (var declarator in node.DescendantsOfKind("function_declarator")) {
			if (declarator.Field("declarator")?.Str().Trim() != name) continue;

			hasConstructor = true;
			var parameters = ParameterReader.Read(declarator);
			if (parameters.Count == 0) return true;
			if (parameters.Count == fields.Count && parameters.Zip(fields).All(p => Normalized(p.First.Type) == Normalized(p.Second.TypeName))) {
				return true;
			}
		}
		return !hasConstructor;
	}

	/**
	 * @brief Type text with `const`, `&` and whitespace removed, for loose comparison
	 * @param type  C++ type text
	 * @return The normalized text, note it also eats `const` inside names like `constant_t`
	 */
	private static string Normalized(string type) =>
		type.Replace("const", "").Replace("&", "").WithoutWhitespace();
}

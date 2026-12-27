/**
 * @file EventType.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief An event struct found in a header (anything deriving from `Event<Self>`) and what Lua can do with it
 * @ingroup tool_reflect
 */

namespace ReflectionGenerator.Model;

/**
 * @brief One public data member of an event
 * @param Name      Member name, used as-is in Lua (`e.position`)
 * @param TypeName  C++ type including any `*` or `&` from the declarator
 * @param LuaType   Lua type for the stubs, or null when Lua can't represent it (which makes the whole event unsupported)
 * @param Readable  False when Lua can see the type but can't build it, which makes the event non-sendable
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record EventField(string Name, string TypeName, string? LuaType, bool Readable)
{
	// Doc comment and position, for the Lua stubs.
	public Origin Origin { get; init; } = Origin.None;
}

/**
 * @brief An event type and the result of the Lua checks on it
 *
 * Unsupported events still go into reflect.json (with SkipReason) but get no
 * Lua registration and no stub. Supported but non-sendable events can be
 * subscribed to from Lua but not sent with `event.send`.
 *
 * @param Name                   Struct name
 * @param Namespace              Innermost enclosing namespace, or null
 * @param Fields                 Public data members in declaration order
 * @param SourceFile             Include path of the header, relative to `--include-root`
 * @param ConstructorCompatible  True if Lua can build it: no fields, no constructor, a default constructor, or one whose parameters match the fields in order
 * @param Supported              True when every field has a Lua type
 * @param Sendable               Supported, constructor-compatible and every field readable
 * @param SkipReason             Why it isn't supported, e.g. `field 'body' has unsupported type 'JPH::Body*'`
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record EventType(
	string Name,
	string? Namespace,
	IReadOnlyList<EventField> Fields,
	string SourceFile,
	bool ConstructorCompatible,
	bool Supported,
	bool Sendable,
	string? SkipReason)
{
	// Plain comments in record bodies: Doxygen folds doc comments here into the record's docs.
	// `Namespace::Name`, or just Name at global scope. Events are deduplicated on this.
	public string QualifiedName => Strings.Qualify(Namespace, Name);

	// Doc comment and position, for the Lua stubs.
	public Origin Origin { get; init; } = Origin.None;
}

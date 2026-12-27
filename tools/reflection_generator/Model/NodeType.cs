/**
 * @file NodeType.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief A `[[ToastNode]]` class as parsed from its header: parent, fields, methods, signals and tick functions
 * @ingroup tool_reflect
 */

namespace ReflectionGenerator.Model;

/**
 * @brief The first base class of a node, as written
 *
 * `public physics::Body` gives Name `Body` and Namespace `physics`. The
 * namespace is resolved later the way C++ does it, innermost scope first
 * (ReflectionGenerator.Analysis.InheritanceOrder).
 *
 * @param Name       Unqualified class name
 * @param Namespace  Qualifier as written, or null; a leading `::` stays in it
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record ParentRef(string Name, string? Namespace);

/**
 * @brief One parameter of a reflected method
 * @param Name     Parameter name, empty when the declaration leaves it out
 * @param Type     Type as source text, e.g. `const std::string&`
 * @param Default  Default argument as source text, or null; defaults make the argument optional from Lua
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record Parameter(string Name, string Type, string? Default);

/**
 * @brief A `[[Reflect]]` data member of a node, or any data member of a `[[ToastStruct]]`
 * @param Name        Member name as written (`m_speed`), Lua stubs strip a leading `m_`
 * @param TypeName    Type as source text
 * @param Kind        Value kind inferred from TypeName
 * @param IsArray     True when the type contains `vector<`
 * @param Attributes  Field attributes with `Reflect` removed
 * @param Default     Initializer as source text (`1.0F`), or null
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record Field(
	string Name,
	string TypeName,
	FieldKind Kind,
	bool IsArray,
	AttributeList Attributes,
	string? Default)
{
	// Doc comment and position, for the Lua stubs.
	public Origin Origin { get; init; } = Origin.None;
}

/**
 * @brief A `[[Reflect]]` member function, callable from Lua and from editor buttons
 * @param Name        Function name; overloads aren't supported: only the first declaration is kept
 * @param ReturnType  Return type as text, for `auto f() -> T` it's the trailing type
 * @param Parameters  Parameters in order
 * @param IsConst     True for a const member function
 * @param Attributes  Method attributes with `Reflect` removed (`Button`, `EditorAction`...)
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record Method(
	string Name,
	string ReturnType,
	IReadOnlyList<Parameter> Parameters,
	bool IsConst,
	AttributeList Attributes)
{
	// Doc comment and position, for the Lua stubs.
	public Origin Origin { get; init; } = Origin.None;
}

/**
 * @brief A `Signal<...>` data member, signals are picked up without `[[Reflect]]`
 * @param Name        Member name
 * @param TypeName    Full type text, e.g. `signals::Signal<i32, f32>`
 * @param Arguments   Template arguments, split at top-level commas
 * @param Attributes  Every attribute on the declaration
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record Signal(
	string Name,
	string TypeName,
	IReadOnlyList<string> Arguments,
	AttributeList Attributes)
{
	// Doc comment and position, for the Lua stubs.
	public Origin Origin { get; init; } = Origin.None;
}

/**
 * @brief Everything the generator knows about one node class
 * @param Name           Class name
 * @param Namespace      Innermost enclosing namespace, or null; nested `namespace a { namespace b {` gives only `b`, so
 *                       write `namespace a::b` instead
 * @param Parent         First base class, or null
 * @param Attributes     Class attributes with `ToastNode` removed, plus any `--attribute` markers
 * @param TickFunctions  Lifecycle methods the class declares itself (`tick`, `init`...), in the order first seen
 * @param Methods        `[[Reflect]]` methods
 * @param Fields         `[[Reflect]]` fields in declaration order
 * @param Signals        Signal members
 * @param SourceFile     Include path of the header
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record NodeType(
	string Name,
	string? Namespace,
	ParentRef? Parent,
	AttributeList Attributes,
	IReadOnlyList<string> TickFunctions,
	IReadOnlyList<Method> Methods,
	IReadOnlyList<Field> Fields,
	IReadOnlyList<Signal> Signals,
	string SourceFile)
{
	// Plain comments in record bodies: Doxygen folds doc comments here into the record's docs.
	// `Namespace::Name`, the key used everywhere (Reflect<>, the registry, parent lookup).
	public string QualifiedName => Strings.Qualify(Namespace, Name);

	// True with the `Interface` attribute: no constructor or destructor is generated, so the editor can't create it.
	public bool IsInterface => Attributes.Has("Interface");

	// Doc comment and position, for the Lua stubs.
	public Origin Origin { get; init; } = Origin.None;
}

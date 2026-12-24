/**
 * @file Attributes.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief The C++ attributes (`[[Reflect, Name("Speed")]]`) read off a declaration
 * @ingroup tool_reflect
 */

using System.Collections;

namespace ReflectionGenerator.Model;

/**
 * @brief One attribute as written in the header: `Range(0.0, 10.0)` is Name `Range`, Args `["0.0", "10.0"]`
 *
 * String arguments lose their quotes; everything else is kept as source
 * text. The generator never evaluates arguments, so `Range(0, MAX)` stores
 * `"MAX"` and it's up to the editor to make sense of it.
 *
 * @param Name  Attribute name, case-sensitive
 * @param Args  Arguments in order, empty for a marker like `ReadOnly`
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record CppAttribute(string Name, IReadOnlyList<string> Args);

/**
 * @brief Ordered, immutable list of attributes on one class, field, method or signal
 *
 * Keeps repeats and source order. The editing methods return a new list.
 *
 * @ingroup tool_reflect
 */
internal sealed class AttributeList(IEnumerable<CppAttribute> items) : IEnumerable<CppAttribute>
{
	private readonly List<CppAttribute> m_items = items.ToList();

	public static AttributeList Empty => new([]);

	/**
	 * @brief Tells whether any attribute has this name
	 * @param name  Attribute name, e.g. `Hidden`
	 * @return True if present, with or without arguments
	 */
	public bool Has(string name) => m_items.Any(a => a.Name == name);

	/**
	 * @brief First argument of the first attribute with this name
	 * @param name  Attribute name, e.g. `Group`
	 * @return The argument without quotes, or null if the attribute is missing or has no arguments
	 */
	public string? FirstArg(string name) => m_items.FirstOrDefault(a => a.Name == name)?.Args.FirstOrDefault();

	/**
	 * @brief Copy without any attribute of this name
	 * @param name  Name to drop, used to strip the `ToastNode` and `Reflect` markers before output
	 * @return The new list
	 */
	public AttributeList Without(string name) => new(m_items.Where(a => a.Name != name));

	/**
	 * @brief Copy with an argument-less attribute added, unless it's already there
	 * @param name  Marker to add, `--attribute` uses this to tag every node of a module
	 * @return This list if the marker exists, otherwise a new one with it appended
	 */
	public AttributeList WithMarker(string name) => Has(name) ? this : new(m_items.Append(new CppAttribute(name, [])));

	/**
	 * @brief Attributes keyed by name, sorted ordinally, in the shape reflect.json and the generated code use
	 *
	 * A repeated attribute keeps only its last occurrence, so
	 * `[[Reflect, Group("A"), Group("B")]]` ends up in group B here, even
	 * though FirstArg() says A.
	 *
	 * @return Name to argument array
	 */
	public SortedDictionary<string, string[]> ByName()
	{
		var result = new SortedDictionary<string, string[]>(StringComparer.Ordinal);
		foreach (var attribute in m_items) {
			result[attribute.Name] = attribute.Args.ToArray();
		}
		return result;
	}

	/**
	 * @brief Enumerates the attributes in source order
	 * @return An enumerator over the list
	 */
	public IEnumerator<CppAttribute> GetEnumerator() => m_items.GetEnumerator();

	/**
	 * @brief Non-generic enumerator for `IEnumerable`
	 * @return The same enumerator as the generic overload
	 */
	IEnumerator IEnumerable.GetEnumerator() => GetEnumerator();
}

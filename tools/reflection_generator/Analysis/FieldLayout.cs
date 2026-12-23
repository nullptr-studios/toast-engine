/**
 * @file FieldLayout.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Sorts a node's fields into the inspector layout set by `Group("...")` and `Subgroup("...")`
 * @ingroup tool_reflect
 */

using ReflectionGenerator.Model;

namespace ReflectionGenerator.Analysis;

/**
 * @brief Fields that share a `Subgroup("...")` inside one group
 * @param Name    Subgroup name as written
 * @param Fields  Fields in declaration order
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record FieldSubgroup(string Name, IReadOnlyList<Field> Fields);

/**
 * @brief Fields that share a `Group("...")`
 * @param Name       Group name as written, it may not start with `~` (Validation reserves that)
 * @param Fields     Fields in the group with no subgroup, in declaration order
 * @param Subgroups  Subgroups sorted by name (ordinal)
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record FieldGroup(string Name, IReadOnlyList<Field> Fields, IReadOnlyList<FieldSubgroup> Subgroups);

// the inspector shows loose fields first then each Group with its Subgroups
/**
 * @brief The inspector layout of a node: loose fields first, then each group with its subgroups
 *
 * Groups sort by name with ordinal comparison, so `"Physics"` comes before
 * `"physics"` and both before `"render"`. Declaration order only survives
 * inside a group. A `Subgroup` without a `Group` is ignored and the field
 * stays loose.
 *
 * Build one with `FieldLayout.From(node.Fields)` and walk it with `InOrder`.
 *
 * @param GlobalFields  Fields with no `Group`
 * @param Groups        Groups sorted by name
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record FieldLayout(IReadOnlyList<Field> GlobalFields, IReadOnlyList<FieldGroup> Groups)
{
	// Doxygen reads a positional record as a function and folds any doc
	// comment in its body into the record's own docs, so the members below
	// carry plain comments.

	// generated indices and lua stubs both follow this order
	// InOrder: every field in layout order. The generated `_all_field_info`
	// array and the Lua stubs both use this order, not declaration order.
	public IEnumerable<Field> InOrder => GlobalFields.Concat(Groups.SelectMany(g => g.Fields.Concat(g.Subgroups.SelectMany(s => s.Fields))));

	// From(fields): builds the layout from a node's fields in declaration order.
	// One pass: loose fields go straight to the global list, grouped ones to a
	// per-group builder. Both dictionaries are SortedDictionary with ordinal
	// comparison, which is what fixes group and subgroup order; nothing else
	// sorts. A Subgroup without a Group is never looked at.
	public static FieldLayout From(IEnumerable<Field> fields)
	{
		var global = new List<Field>();
		var groups = new SortedDictionary<string, GroupBuilder>(StringComparer.Ordinal);

		foreach (var field in fields) {
			var group = field.Attributes.FirstArg("Group");
			if (group is null) {
				global.Add(field);
				continue;
			}

			if (!groups.TryGetValue(group, out var builder)) {
				groups[group] = builder = new GroupBuilder();
			}
			builder.Add(field, field.Attributes.FirstArg("Subgroup"));
		}

		return new FieldLayout(global, groups.Select(g => g.Value.Build(g.Key)).ToList());
	}

	// GroupBuilder: collects one group's fields while From() walks the list.
	private sealed class GroupBuilder
	{
		// fields with no subgroup
		private readonly List<Field> m_fields = [];
		// subgroup name to its fields; sorted, which fixes the subgroup order
		private readonly SortedDictionary<string, List<Field>> m_subgroups = new(StringComparer.Ordinal);

		// Add(field, subgroup): puts a field in the group, or in the named subgroup
		public void Add(Field field, string? subgroup)
		{
			if (subgroup is null) {
				m_fields.Add(field);
				return;
			}

			if (!m_subgroups.TryGetValue(subgroup, out var list)) {
				m_subgroups[subgroup] = list = [];
			}
			list.Add(field);
		}

		// Build(name): freezes the collected fields into a FieldGroup
		public FieldGroup Build(string name) =>
			new(name, m_fields, m_subgroups.Select(s => new FieldSubgroup(s.Key, s.Value)).ToList());
	}
}

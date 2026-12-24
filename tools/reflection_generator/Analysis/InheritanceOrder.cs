/**
 * @file InheritanceOrder.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Orders nodes so every parent comes before its children
 * @ingroup tool_reflect
 */

using ReflectionGenerator.Model;

namespace ReflectionGenerator.Analysis;

/**
 * @brief Parent-first ordering of the nodes of one module
 * @ingroup tool_reflect
 */
internal static class InheritanceOrder
{
	// a generated header includes its parent's header so parents have to come first
	/**
	 * @brief Sorts nodes parent-first, keeping input order otherwise
	 *
	 * `child.generated.hpp` includes `parent.generated.hpp` and its NodeInfo
	 * points at `Reflect<Parent>::type_info`, so the registration order has
	 * to be parent first. Parents from another module (an engine node used as
	 * base by an extension) aren't in the list and are simply skipped; they're
	 * linked by name at runtime. A cycle doesn't hang the sort: it's cut where
	 * it was entered.
	 *
	 * @param nodes  Nodes of the module, in header order
	 * @return The same nodes, each after its parent
	 */
	public static IReadOnlyList<NodeType> Sort(IReadOnlyList<NodeType> nodes)
	{
		var indexByName = new Dictionary<string, int>();
		for (var i = 0; i < nodes.Count; i++) {
			indexByName[nodes[i].QualifiedName] = i;
		}

		// Resolve each parent to an index once. Null means "no parent in this
		// module", which ends a chain just like a root node does.
		var parents = nodes.Select(n => ParentIndex(n, indexByName)).ToList();
		var placed = new bool[nodes.Count];
		var order = new List<int>();

		for (var start = 0; start < nodes.Count; start++) {
			// climb to an ancestor that is already placed or to the start of a cycle then emit top down
			// For each node in input order: walk up through unplaced ancestors,
			// then place that chain from the top. Already-placed ancestors stop
			// the walk, so each node is placed exactly once. The chain.Contains
			// check is what breaks cycles (A : B, B : A); it's a linear scan, which
			// is fine for inheritance chains a few levels deep.
			var chain = new List<int>();
			for (int? current = start; current is { } i && !placed[i] && !chain.Contains(i); current = parents[i]) {
				chain.Add(i);
			}

			chain.Reverse();
			foreach (var i in chain) {
				placed[i] = true;
				order.Add(i);
			}
		}

		return order.Select(i => nodes[i]).ToList();
	}

	// looks the parent up from the innermost namespace outwards like c++ does
	/**
	 * @brief Finds a node's parent in this module
	 *
	 * `: Base` inside `namespace game::ai` tries `game::ai::Base`, then
	 * `game::Base`, then `Base`. A written `::Base` only matches at global scope.
	 *
	 * @param node         Node whose parent to find
	 * @param indexByName  Qualified name to index in the node list
	 * @return The parent's index, or null if it has none or lives in another module
	 */
	private static int? ParentIndex(NodeType node, Dictionary<string, int> indexByName)
	{
		if (node.Parent is null) return null;

		var written = Strings.Qualify(node.Parent.Namespace, node.Parent.Name);
		if (written.StartsWith("::", StringComparison.Ordinal)) {
			return indexByName.TryGetValue(written[2..], out var global) ? global : null;
		}

		var scope = node.Namespace;
		while (true) {
			if (indexByName.TryGetValue(Strings.Qualify(scope, written), out var index)) return index;
			if (scope is null) return null;

			var cut = scope.LastIndexOf("::", StringComparison.Ordinal);
			scope = cut < 0 ? null : scope[..cut];
		}
	}
}

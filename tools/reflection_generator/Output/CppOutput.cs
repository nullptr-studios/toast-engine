/**
 * @file CppOutput.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Writes the generated C++: one header per node and the module's registration file
 * @ingroup tool_reflect
 */

using ReflectionGenerator.Model;

namespace ReflectionGenerator.Output;

/**
 * @brief C++ writer
 *
 * Files land flat in `--output`:
 * - `<slug>.generated.hpp` per node, where slug is the lowercased class
 *   name, with its `Reflect<T>` specialization. Only generated code includes
 *   it: `reflect.generated.cpp`, the node's `.type_info.cpp`, and the
 *   generated headers of its subclasses. The node's own header doesn't.
 * - `<slug>.type_info.cpp` per node with `--split-typeinfo`.
 * - `reflect.generated.cpp` with the register function.
 *
 * Two nodes with the same name in different namespaces get the same slug
 * and overwrite each other's header.
 *
 * @param templates      Template renderer
 * @param outputDir      The `--output` folder
 * @param registerFn     Name of the generated register function (`--register-fn`)
 * @param splitTypeInfo  Write per-node type info files (`--split-typeinfo`)
 * @param apiMacro       Export macro put on the explicit instantiations (`--api-macro`)
 * @ingroup tool_reflect
 */
internal sealed class CppOutput(Templates templates, string outputDir, string registerFn, bool splitTypeInfo, string apiMacro)
{
	/**
	 * @brief Renders and writes every C++ file for the module
	 *
	 * Only supported events are registered; unsupported ones are still in
	 * reflect.json. Struct and asset headers are included by
	 * `reflect.generated.cpp` in ordinal order, deduplicated.
	 *
	 * @param nodes    Nodes in registration order (parents first)
	 * @param events   Every event found
	 * @param structs  `[[ToastStruct]]` types
	 * @param assets   `[[ToastAsset]]` types
	 */
	public void Write(IEnumerable<NodeType> nodes, IEnumerable<EventType> events, IEnumerable<StructType> structs, IEnumerable<AssetType> assets)
	{
		var all = nodes.ToList();
		var moduleTypes = all.Select(n => n.QualifiedName).ToHashSet();
		var views = all.Select(n => NodeView.From(n, splitTypeInfo, moduleTypes)).ToList();

		foreach (var node in views) {
			Emit($"{node.Slug}.generated.hpp", templates.Render("node.generated.hpp.scriban", "node", node));
			if (splitTypeInfo) {
				Emit($"{node.Slug}.type_info.cpp", templates.Render("node.type_info.cpp.scriban", "node", node));
			}
		}

		var eventViews = events.Where(e => e.Supported).Select(EventView.From).ToList();
		var structViews = structs.Select(StructView.From).ToList();
		var assetViews = assets.Select(AssetView.From).ToList();
		var includes = structViews.Select(v => v.SourceFile).Concat(assetViews.Select(v => v.SourceFile)).Distinct().Order(StringComparer.Ordinal).ToList();
		var registry = new RegistryView(views, eventViews, structViews, assetViews, includes, registerFn, splitTypeInfo, apiMacro);
		Emit("reflect.generated.cpp", templates.Render("reflect.generated.cpp.scriban", "registry", registry));
	}

	/**
	 * @brief Writes one file into the output folder, skipping it if unchanged
	 * @param fileName  File name inside `--output`
	 * @param content   Rendered text
	 */
	private void Emit(string fileName, string content) => OutputFile.WriteIfChanged(Path.Combine(outputDir, fileName), content);
}

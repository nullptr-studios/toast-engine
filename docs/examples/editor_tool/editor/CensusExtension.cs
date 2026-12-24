/**
 * @file CensusExtension.cs
 * @brief The extension entry point: registers the two census tools.
 */

using editor.Extensions;

namespace editor.Census;

//! [extension]
public sealed class CensusExtension : IEditorExtension {
	public void Register(IEditorHost host) {
		// the first version from tutorial 7, in the bottom drawer
		host.AddToastTool(new CensusTool(host, polished: false));
		// the same tool rebuilt with the editor's components in tutorial 8, in a side dock
		host.AddToastTool(new CensusTool(host, polished: true));
	}
}
//! [extension]

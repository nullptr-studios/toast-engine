/**
 * @file CensusTool.cs
 * @brief The dockable tool: identity, placement and the view it shows.
 */

using Avalonia.Controls;
using editor.Extensions;

namespace editor.Census;

//! [tool]
public sealed class CensusTool : ToastTool {
	private readonly IEditorHost m_host;
	private readonly bool m_polished;
	private CensusViewModel? m_vm;

	public CensusTool(IEditorHost host, bool polished) {
		m_host = host;
		m_polished = polished;
	}

	public override string Id => m_polished ? "census" : "census.basic";
	public override string Title => m_polished ? "Node census" : "Node census (basic)";
	public override string Icon => "ListTree";    // any Lucide icon name
	public override ToolPlacement Placement => m_polished ? ToolPlacement.Side : ToolPlacement.Toast;

	// called once per extension load; the dock keeps a placeholder across hot reloads
	public override Control CreateView() {
		m_vm = new CensusViewModel(m_host);
		return m_polished ? new CensusPanel { DataContext = m_vm } : new CensusView { DataContext = m_vm };
	}

	public override void Shown() => m_vm?.Refresh();

	// the filter survives a rebuild of the extension
	public override string? SaveState() => m_vm?.Filter;
	public override void RestoreState(string? state) {
		if (m_vm is not null && state is not null) m_vm.Filter = state;
	}

	// drop the native subscription before the extension's assembly unloads
	public override void Disposed() {
		m_vm?.Dispose();
		m_vm = null;
	}
}
//! [tool]

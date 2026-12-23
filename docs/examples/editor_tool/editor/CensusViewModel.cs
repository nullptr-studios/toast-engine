/**
 * @file CensusViewModel.cs
 * @brief Sends RequestNodeCensus, listens for NodeCensusReport and holds what the views show.
 */

using System;
using System.Collections.ObjectModel;
using System.Linq;
using System.Runtime.InteropServices;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using editor.Engine;
using editor.Extensions;
using Proto.Events;

namespace editor.Census;

/// One row: a node type and how many there are.
public sealed record CensusRow(string Type, uint Count, double Share);

/// One node tree the engine has.
public sealed record OwnerRow(string Name, bool Drawn, bool Advancing) {
	public string State => Advancing ? "running" : Drawn ? "shown" : "idle";
}

//! [vm]
public sealed partial class CensusViewModel : ObservableObject, IDisposable {
	// the native export, as a delegate type; looked up on every call (see OwnerCount)
	[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
	private delegate int OwnerCountFn();

	private readonly IEditorHost m_host;
	private readonly Listener m_listener = new();
	private NodeCensusReport? m_last;

	[ObservableProperty] private bool m_includeDisabled;
	[ObservableProperty] private string m_filter = "";
	[ObservableProperty] private string m_summary = "Not counted yet";
	[ObservableProperty] private bool m_hasTree;

	public ObservableCollection<CensusRow> Rows { get; } = [];
	public ObservableCollection<OwnerRow> Owners { get; } = [];

	public CensusViewModel(IEditorHost host) => m_host = host;

	[RelayCommand]
	public void Refresh() {
		// Subscribe right before asking. Subscribing does nothing while the native module isn't
		// loaded, and a native hot reload registers the reply type anew, so a subscription made
		// once in the constructor can go stale. Subscribing again replaces the old one.
		// Replies arrive on the engine's tick thread; SubscribeOnUiThread posts them to Avalonia's.
		m_listener.SubscribeOnUiThread<NodeCensusReport>(OnReport);
		var result = Events.Send(new RequestNodeCensus { IncludeDisabled = IncludeDisabled });
		if (result != 0) {
			// -1: no loaded module registered the message (native side not loaded), -2: it didn't parse
			Summary = "The engine side isn't loaded";
			m_host.LogWarning($"RequestNodeCensus was not delivered ({result})");
		}
	}

	//! [undo]
	// The change happens in C++, inside IWorkspace::record, so it lands in the History panel and
	// Ctrl+Z undoes it like any inspector edit. Both events are processed in order in the same poll.
	[RelayCommand]
	private void Disable(CensusRow row) {
		Events.Send(new SetTypeEnabled { Type = row.Type, Enabled = false });
		Refresh();
	}
	//! [undo]

	partial void OnIncludeDisabledChanged(bool value) => Refresh();
	partial void OnFilterChanged(string value) => Rebuild();

	private void OnReport(NodeCensusReport report) {
		m_last = report;
		Owners.Clear();
		foreach (var owner in report.Owners) Owners.Add(new OwnerRow(owner.Name, owner.Drawn, owner.Advancing));
		HasTree = report.Tree.Length > 0;
		Summary = HasTree
			? $"{report.Total} nodes in {report.Tree}, {report.Counts.Count} types, {OwnerCount()} trees in the engine"
			: "Open a scene tab to count its nodes";
		Rebuild();
	}

	private void Rebuild() {
		Rows.Clear();
		if (m_last is null) return;
		var max = m_last.Counts.Count > 0 ? m_last.Counts.Max(t => t.Count) : 1u;
		foreach (var t in m_last.Counts.Where(t => t.Type.Contains(Filter, StringComparison.OrdinalIgnoreCase)))
			Rows.Add(new CensusRow(t.Type, t.Count, (double)t.Count / max));
	}

	// A direct call into the native module, on the engine's tick thread. Looked up each time on
	// purpose: a hot reload of the extension loads a new DLL and an old delegate would dangle.
	private int OwnerCount() {
		var fn = m_host.Export<OwnerCountFn>("census_owner_count");
		return fn is null ? 0 : m_host.OnTickThread(() => fn());
	}

	public void Dispose() => m_listener.Dispose();
}
//! [vm]

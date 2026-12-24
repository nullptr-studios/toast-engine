@page editor_manual_history Undo, redo and autosave

@tableofcontents

Undo in Toast Engine isn't a stack. Every change to a scene makes a new revision, and
the revisions form a graph, like commits in git. Undo three steps, make a
different change, and the three steps you undid are still there on their own
branch. You can go back to them, copy one of them onto where you are now, or
merge the whole branch in.

Most of the time you won't notice: Ctrl+Z and Ctrl+Y do what they do everywhere.
The graph is there for the day you undo too far and then touch something.

## Undo and redo

| Keys | Does |
|---|---|
| Ctrl+Z | Go to the parent of the current revision |
| Ctrl+Shift+Z or Ctrl+Y | Go to the newest revision whose parent is the current one |

Both are also in the Edit menu and on the History panel's toolbar. They act on the
front scene tab only, and only when focus is in the viewport, Hierarchy,
Inspector or History, so Ctrl+Z in a text box undoes your typing and not the
scene.

Each tab has its own history. It starts when you open the file and ends when you
close the tab; it isn't saved with the scene.

What counts as one step:

- Every Hierarchy action: create, delete, rename, move, reparent, duplicate,
  paste, change type, promote, spawn a prefab.
- A gizmo drag, from press to release.
- An Inspector edit. Typing in a box or scrubbing a number joins into one step
  until you stop for about 450 ms, or move to another field, node or tab. Pasting
  a whole group or card is one step too.
- Clicking a method button on a node ("Function invoked").
- Changes an extension tool records through the editor SDK, like mafia-voxels' voxel
  edits.

Edits that don't change anything (setting a value to what it already was) make no
revision.

## The History panel

Open it from **Tools > History**. It lists the active tab's revisions, newest at
the top, with a graph on the left.

@image html editor_history_panel.svg "The History panel. Toolbar: Undo (1), Redo (2), Switch to selected revision (3), Cherry-pick (4) and Merge (5). The big dot is the current revision, the gray line a second branch"

| Column | Shows |
|---|---|
| (graph) | Dots and lines. The big dot is where the scene is now, the red line is the chain back from it, and rows newer than the current one are drawn muted (they're what Redo would walk into) |
| Node | The node the change touched |
| Operation | What happened, with an icon: "Created", "Deleted", "Renamed", "Moved", "Reparent", "Change type", "Duplicated", "Spawn prefab", "Pasted", "Promote to prefab", "Function invoked", "Cherry-pick", "Merge", or the field's name for a value change |
| Previous / Current | The value before and after, for value changes |

The toolbar has, left to right: Undo, Redo, "Switch to selected revision",
"Cherry-pick selected revision" and "Merge selected revision". A row's context
menu has the last three as "Go to revision", "Cherry-pick revision" and "Merge
revision", and the Edit menu has them as Checkout, Cherry-pick and Merge revision.
Double-clicking a row goes to it.

### A worked example

@htmlonly
<pre class="mermaid">
flowchart BT
  R0((Initial state)) --> R1[Created Crate]
  R1 --> R2[position changed]
  R2 --> R3[Renamed Crate to Box]
  R1 --> R4[Created Lamp]
  R4 --> R5[intensity changed]
  style R5 stroke:#ff1659,stroke-width:3px
</pre>
@endhtmlonly

You created a crate, moved it, renamed it, then pressed Ctrl+Z twice and created a
lamp instead. You're at "intensity changed" (outlined). The move and the rename
aren't gone:

| You want | Do | Result |
|---|---|---|
| The renamed crate back, without the lamp | select "Renamed Crate to Box", **Switch to selected revision** | the scene becomes exactly that revision; the lamp branch stays in the graph to come back to |
| The lamp, plus the move | select "position changed", **Cherry-pick** | that one change is reapplied on top of where you are, as a new revision |
| The lamp, plus everything on the other branch | select "Renamed Crate to Box", **Merge** | both branches combined into a new revision with two parents |

Cherry-pick takes one revision's own change (its difference from its parent). It
isn't offered on the initial state or on a merge revision. Merge takes everything
on the other branch since the two split.

### When a merge conflicts

Cherry-pick and merge are three-way merges done per node, by uid. For each node
they compare its name, type, every field, its Lua variable overrides, whether it
exists, and where it sits among its siblings. If both sides changed the same thing
differently, the "Resolve history conflicts" window lists every conflict:

@image html editor_history_conflicts.svg "Resolve merge conflicts with two conflicts on the Gate node: open_speed resolved to Incoming (1), and position set to Custom with a value typed into the Vector 3 box (2)"

| Column | Is |
|---|---|
| Base | the value where the branches split |
| Current | the value where you are |
| Incoming | the value on the revision you're bringing in |
| Resolution | your pick: one of the three, or a custom value you type |

Nothing is applied until you press **Resolve**. Closing the window or pressing
Cancel drops the whole merge. A child whose parent was deleted on the other side
is dropped rather than left floating.

### When history is unavailable

The buttons gray out while:

- a game is playing in any tab (the panel shows nothing then);
- an Inspector edit is still open, which lasts about half a second after your
  last keystroke ("Finish the current inspector edit before navigating history"
  if you manage to try anyway);
- the editor is still waiting for the engine to apply the previous step.

"History lost synchronization with the workspace" means the panel and the engine
disagree about where you are. It shouldn't happen; close and reopen the tab to
start clean.

## How it works underneath

@htmlonly
<pre class="mermaid">
sequenceDiagram
  participant UI as Editor app (C#)
  participant WS as Workspace (C++)
  UI->>WS: an edit (NodeChangeParam, WorkspaceMoveNodeTo...)
  WS->>WS: snapshot before, apply, snapshot after
  WS-->>UI: WorkspaceHistoryCommitted (before, after, what changed)
  Note over UI: adds a revision to the graph
  UI->>WS: Ctrl+Z: WorkspaceApplyHistorySnapshot(parent)
  WS->>WS: rebuild the whole tree from the snapshot
  WS-->>UI: WorkspaceHistorySnapshotApplied
</pre>
@endhtmlonly

The revision graph lives in the C# app. The engine only takes snapshots, applies
them and runs merges. A snapshot is the whole tree serialized as a binary editor
prefab. That makes undo exact no matter what changed (an extension can't forget to
record part of an edit), and it costs two serializations of the scene per edit,
which you'll feel on very large scenes.

\hood
Applying a snapshot rebuilds the entire tree: every node is a new object
afterwards. An extension holding a `toast::Box` to a node across an undo holds a dead
box; look nodes up by uid instead (`editor::IWorkspace::find`). The
multi-selection is lost on undo, and the focused node is found again by uid.
Snapshots compare byte for byte, which is how no-op edits are spotted. Only one
merge can be pending at a time. An extension records its own undo steps with
`editor::IWorkspace::record` (@ref editor_extensions_cpp); the event list is in
@ref arch_editor.
\endhood

## Autosave

Every 60 seconds the editor writes each unsaved scene tab, Data or Schema editor
file and extension document to `.toast/autosaves/`, named by the asset's uid. Your
real files are never touched by autosave. A normal save, or answering "Don't Save"
when you close, deletes the autosave.

| Setting (Project Settings > Editor) | Default | Range |
|---|---|---|
| `editor.autosave.enabled` | on | |
| `editor.autosave.interval_seconds` | 60 | 10 to 3600 |

Pressing Play also writes an autosave of the tab first, if it has unsaved changes.
A never-saved tab is autosaved under its root node's uid.

### Recovering

If the editor crashed or was killed with unsaved work, the next time you open that
file you get "Recover Autosave": "'level.tnode' has autosaved changes newer than
the file. Recover them?"

@image html editor_history_recover.svg "Recover Autosave, shown when the autosave is newer than the file you opened"

- **Recover** opens the autosaved content. The tab starts modified, and nothing is
  written to your file until you save.
- **Discard** (or closing the dialog) deletes the autosave and opens the file as it
  is on disk.

A recovered tab starts with a fresh history: the undo graph of the session that
crashed isn't in the autosave.

Next: @ref editor_manual_logs.

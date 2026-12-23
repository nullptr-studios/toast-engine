@page scripting_overview_hot_reload Hot reload

@tableofcontents

Save a script while you're editing and every node that uses it reloads it in place, without restarting the level.
Here's the whole trip from your text editor to the node:

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant You as Your text editor
  participant AM as Asset manager
  participant Ev as Event queue
  participant Own as Editor workspace
  participant N as Each node using the script
  You->>AM: save grunt.lua
  Note over AM: next frame, assets step:<br/>swap the script's bytes
  AM->>Ev: ScriptAssetReloaded(uid)
  Note over Ev: start of the following frame
  Ev->>Own: reloadScriptsUsing(uid)
  Note over Own: only if the workspace<br/>is in edit mode
  Own->>N: reloadScripts()
  N->>N: onDisable, _end, destroy (old instances)
  N->>N: save variables and editor signal connections
  N->>N: load the new source into fresh tables
  N->>N: restore matching variables, reconnect signals
  N->>N: load, init, begin, onEnable (new instances)
</pre>@endhtmlonly

In detail, each node:

1. Winds its old script instances down with `onDisable`, `_end` and `destroy`, but only the ones the node had
   actually reached. A node that never got `begin` doesn't get `_end`.
2. Remembers every exported variable's current value (with its kind and whether it's an array), and every signal
   connection the editor made to the script's own signals.
3. Loads the new source into fresh tables, which also re-reads the variable list and the tick mask.
4. Copies a saved value back only when the new script still declares that variable with the same kind and the same
   arrayness. Change `M.speed = 4.0` to `M.speed = "fast"` and the variable takes the new default.
5. Reconnects the editor's signal connections by target UID.
6. Replays `load`, `init`, `begin` and `onEnable` on the new instances, up to wherever the node had got before.

The C++ side of the node doesn't notice. Its fields, children and transform stay as they were. Each node logs a
line like `Reloaded scripts on Door (…): 3 value(s) preserved`.

### What survives and what doesn't

| Thing | After a reload |
|---|---|
| Exported variables (inspector values) | Kept, if the name, kind and arrayness still match |
| Signal connections made in the editor | Kept |
| C++ fields of the node, its children, its transform | Untouched |
| Private `_` fields | Reset: the chunk runs again from the top, then `init` runs |
| File-level `local`s | Reset, same reason |
| Event subscriptions and signal connections the script made | Gone with the old instance; `init` makes them again |
| Closures from the old script stored somewhere (a `defer`, a callback) | Raise an error if they run, see below |

A closure from the old script that runs after the reload finds its `self` unloaded and raises
`this script instance was unloaded (the script was reloaded or its node destroyed); stale references to self cannot be used`.
That's deliberate: silently running old code against a new table is worse.

### When it doesn't happen

Hot reload only happens in an editor workspace that's being edited. While you're playing, the running game keeps the
script it started with. Reloading means replaying the lifecycle, and doing that under a running game would throw away
its state halfway through a frame. Stop playing and the edit-mode tree already has the new script, so the next Play
uses it. A shipped game never hot reloads scripts.

@image html scripting_hot_reload_log.svg "The Logs panel after saving spinner.lua, newest line on top: the asset manager reloads the file (1), then the scripts on Spinner and Orbit restart with their values kept (2)"

\hood
The path is `AssetManager::applyPendingReloads()` → `event::ScriptAssetReloaded` → the engine's listener calls
`INodeOwner::reloadScriptsUsing()` on every owner (it returns at once unless `isEditing()`, which only an editor
workspace in edit mode answers true), then `World::hotReloadScripts()`, which recomputes the tick schedule. The
per-node work is `Node::reloadScripts()`, which calls `Node::onScriptsReloading()` before tearing the runtime down and
`Node::onScriptsReloaded()` after, so a C++ node holding Lua references can drop and rebuild them. A runtime still
executing when it's replaced (a script that caused its own node's reload) is parked by `ScriptRuntime::retire()` and
freed by `ScriptRuntime::drainRetired()` at the end of the frame.

When an extension reloads, `LuaState::refreshTypeMarkers()` rebuilds `Events`, the type markers and `Schemas` in every
interpreter. Markers for types that went away stay behind as stale globals until the interpreter closes, and bound
functions of an unloaded extension raise `<name> belongs to an extension that is not loaded anymore`.
\endhood

Back to @ref scripting_overview. Next: @ref scripting_lifecycle

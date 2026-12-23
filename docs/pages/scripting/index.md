@page scripting Scripting

@tableofcontents

Gameplay code in Toast Engine is usually Lua. A script is a `.lua` asset you attach to a node: it gets that node as `self`,
runs when the node ticks, and shows its variables in the inspector. When you save the file, the editor reloads it in
place without restarting anything. C++ is still there for the heavy parts (new node types, systems that touch
thousands of things a frame), and the two share the same reflection data, so a reflected C++ field is just
`self.speed` from Lua.

If you've never written a Toast Engine script, do @ref start_scripting first. It takes ten minutes and leaves you with
something moving on screen. Then @ref tutorial_lua_object builds a complete game object in Lua. The pages below are
the manual for everything after that.

## The pages

| Page | What it covers |
|---|---|
| @subpage scripting_overview | What a script is, where scripts live, attaching them, the globals, and the map to the pages below |
| @subpage scripting_lifecycle | Every callback a script can define, when it runs, on which thread, and in the editor vs. in Play |
| @subpage scripting_nodes | `self`, other nodes, fields, built-in methods, finding, creating, enabling |
| @subpage scripting_events | Listening to and sending events; C++ signals and script signals |
| @subpage scripting_vars | Which script fields become inspector variables, the annotations, prefab overrides |
| @subpage scripting_debugging | Errors, silent failures, logging, debug drawing, the console, Tracy |
| @subpage scripting_recipes | Complete scripts: a state machine, timers, coroutine sequences, spawning from a pool, driving C++ nodes |
| @subpage lua_api | The generated reference for every global, class and event a script can see |

Some of these have pages of their own underneath:

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10, style=rounded]; edge [arrowhead=none];
  S [label="Scripting", style="rounded,filled", fillcolor="#e8eef7"];
  O [label="Lua in Toast Engine"]; L [label="Lifecycle"]; N [label="Nodes"]; E [label="Events and signals"];
  V [label="Variables"]; D [label="Debugging"]; R [label="Recipes"]; A [label="Lua API reference"];
  O1 [label="The built-in Lua API"]; O2 [label="Interpreters, groups, threads"];
  O3 [label="Autocomplete"]; O4 [label="Hot reload"];
  N1 [label="Calling other nodes"]; N2 [label="Assets from Lua"];
  S -> O; S -> L; S -> N; S -> E; S -> V; S -> D; S -> R; S -> A;
  O -> O1; O -> O2; O -> O3; O -> O4;
  N -> N1; N -> N2;
}
@enddot

## Where to look

| You want to... | Go to |
|---|---|
| Write your first script | @ref start_scripting |
| Know which callback to put code in | @ref scripting_lifecycle |
| Move a node, rotate it, read another node's position | @ref scripting_nodes, @ref scripting_overview_globals |
| Get an answer back from another node's script | @ref scripting_nodes_calls |
| React to a key, a collision, damage | @ref scripting_events (and your input or physics extension's docs) |
| Let a designer tune a value | @ref scripting_vars |
| Read a data table or a curve | @ref scripting_nodes_assets |
| Spawn something | @ref scripting_nodes "Making and removing nodes" |
| Set up VS Code completion | @ref scripting_overview_autocomplete |
| Understand why a global disappeared or a call was late | @ref scripting_overview_interpreters |
| Know what survives saving a script | @ref scripting_overview_hot_reload |
| Fix a script that errors or does nothing | @ref scripting_debugging |
| Look up what an error message means | @ref scripting_debugging_all_messages "Every message a script can cause" |
| Write a state machine, a timer, a spawner | @ref scripting_recipes |
| Look up a function's exact signature | @ref lua_api |
| Expose your own C++ functions and types to Lua | @ref manual_extensions, @ref tutorial_lua_object |

## When to reach for C++ instead

Lua is the default for gameplay, but it's not always the right tool. Write a C++ node type when:

| Situation | Why C++ |
|---|---|
| Hundreds or thousands of instances tick every frame | A script call per node per frame adds up; a C++ tick is a plain function call |
| Other code needs to find it by type, or read its fields | Script variables aren't visible to other scripts or to `searchType`; reflected fields are |
| It's a reusable feature for several games | It belongs in an extension with a proper API |
| It needs something Lua can't reach | Prefab spawning, destroying nodes, settings, threads, files through the engine |

The two mix well. A common pattern is a small C++ node type with the hot loop and a few reflected fields and methods,
plus a script on each instance for the per-level behavior. @ref manual_node_choice walks through that decision with
examples.

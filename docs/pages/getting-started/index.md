@page getting_started Getting started

@tableofcontents

This section gets you from an empty disk to knowing your way around every part
of the engine. It doesn't build a game. It installs the tools, shows you the
editor, and then gives every system one short page: what it is, the handful of
calls you'll use all the time, and a small example. Each page ends with links
to the manual pages that go all the way down.

Read the first four in order. After that, the topic pages work in any order,
though they're listed roughly in the order you'll need them. When you're done,
@ref tutorial_coin_rush, @ref tutorial_pong and @ref tutorial_tetris put it all
together in real games.

@dot
digraph start {
  rankdir=TB; nodesep=0.12; ranksep=0.28; newrank=true;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=11, height=0.34, margin="0.1,0.05"];
  edge [color="#888888", arrowsize=0.6];
  node [color="#E5322D"];
  what [label="What it is", URL="\ref start_what_is_toast"];
  install [label="Install", URL="\ref start_install"];
  tour [label="Editor tour", URL="\ref start_editor_tour"];
  { rank=same; what -> install -> tour; }
  node [color="#555555"];
  nodes [label="Nodes", URL="\ref start_nodes"];
  scenes [label="Scenes", URL="\ref start_scenes"];
  script [label="Lua scripts", URL="\ref start_scripting"];
  cpp [label="C++ nodes", URL="\ref start_cpp_nodes"];
  frame [label="The frame", URL="\ref start_frame"];
  events [label="Events", URL="\ref start_events"];
  { rank=same; nodes -> scenes -> script -> cpp -> frame -> events; }
  assets [label="Assets", URL="\ref start_assets"];
  settings [label="Settings", URL="\ref start_settings"];
  ext [label="Extensions", URL="\ref start_extensions"];
  window [label="Window, input", URL="\ref start_window_input"];
  debug [label="Debugging", URL="\ref start_debugging"];
  ship [label="Shipping", URL="\ref start_shipping"];
  { rank=same; assets -> settings -> ext -> window -> debug -> ship; }
  games [label="Make a game: Coin Rush, Pong or Tetris", color="#E5322D", URL="\ref tutorials"];
  what -> nodes [style=invis]; install -> scenes [style=invis]; tour -> script [style=invis];
  nodes -> assets [style=invis]; scenes -> settings [style=invis]; script -> ext [style=invis];
  cpp -> window [style=invis]; frame -> debug [style=invis]; events -> ship [style=invis];
  assets -> games [style=invis];
}
@enddot

## Set up

| Page | What you get out of it |
|---|---|
| @subpage start_what_is_toast | The idea behind the engine: the core versus what you plug in, one frame from top to bottom, and what Toast Engine deliberately doesn't do |
| @subpage start_install | Download the editor, let it download an engine, make your first project |
| @subpage start_editor_tour | Where everything is in the editor, how play mode works, and the shortcuts you'll use every minute |

## The engine, one system at a time

| Page | What you get out of it | Goes deeper in |
|---|---|---|
| @subpage start_nodes | Nodes, Node3D, the tree, parents and children, finding nodes, enabling and disabling | @ref manual_nodes, @ref manual_world |
| @subpage start_scenes | Scenes and prefabs: what's in a `.tnode` file, instancing, overriding a prefab's values | @ref manual_world |
| @subpage start_scripting | Lua scripts on nodes: `self`, the lifecycle and tick functions, Inspector variables, hot reload | @ref api_scripting |
| @subpage start_cpp_nodes | A node class in C++: inheritance, tick functions, and the reflection attributes you'll use most | @ref manual_reflection, @ref tools_reflection |
| @subpage start_frame | What happens in one frame: tick phases, delta time, fixed ticks, and running in parallel | @ref manual_ticking, @ref manual_time |
| @subpage start_events | Events for "something happened, anyone care?", signals for "tell these nodes" | @ref manual_events, @ref manual_signals |
| @subpage start_assets | Asset types, URIs, loading and handles, data schemas | @ref manual_assets, @ref manual_data_schemas |
| @subpage start_settings | Engine, project and extension settings, where they're stored, reading them from code | @ref manual_settings |
| @subpage start_extensions | What an extension is, the `.toast` manifest, load order, services | @ref manual_extensions, @ref manual_services |
| @subpage start_window_input | The window and its events, reading input, and drawing debug shapes | @ref manual_window, @ref manual_debug_draw, @ref tutorial_input |
| @subpage start_debugging | The log, breakpoints in your code editor, the console, script errors, Tracy | @ref manual_logging, @ref manual_console, @ref scripting_debugging |
| @subpage start_shipping | Development and release builds, baking, packing, the player | @ref tutorial_shipping, @ref manual_player |

## Reference while you learn

| Page | What it's for |
|---|---|
| @subpage start_build | Building the engine and the editor from source. Skip it unless you want to change the engine itself |
| @subpage start_glossary | Every word on this site that means something specific in Toast Engine |

Keep the glossary open in another tab. Words like *box*, *owner*,
*extension* and *run mode* have exact meanings here, and the rest of the
docs use them without stopping to explain.

## Official extensions

Input, audio, curves and crash reports don't come with the engine. We maintain an
extension for each, and @subpage start_official_extensions has one page per
extension to get you going.

If you already know which part of the engine you're here for, the
@ref index "home page" has a shorter route for extension authors, engine
programmers and editor tool authors.

Next: @ref start_what_is_toast

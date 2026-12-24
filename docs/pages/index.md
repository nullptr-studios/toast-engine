# Toast Engine

Toast Engine is a build-your-own, modular game engine framework. The core gives you
the world, events, assets, scripting and tooling. You plug in or write the
renderer, input, physics and UI, so you control everything that happens in a
frame.

@image html start_home_editor.svg "A voxel level from John Mafia in the editor"

The core holds what every game needs no matter its genre: a tree of nodes that
ticks in parallel, a message bus, assets with hot reload, Lua, settings,
logging and profiling, plus a full editor. Everything with an opinion about how
your game looks, sounds or feels is an extension you can read, swap or write
from scratch, and the docs show you how to write your own.

## Where to start

Pick the line that sounds most like you.

| You are | Start here | Then |
|---|---|---|
| **New to game engines**, or new to Toast Engine and want to make a game | @ref getting_started. It covers installing the editor and a tour of the editor, then gives every engine system one short page: nodes, scenes, scripting, C++ node classes, the frame, events, assets and the rest | @ref tutorial_coin_rush, @ref tutorial_pong and @ref tutorial_tetris to make whole games, then @ref manual for how each system works in depth |
| **Writing an extension**: a renderer, an input system, a gameplay system other projects can use | @ref tutorial_engine_extension, then @ref manual_extensions for every manifest key and load-order rule | @ref manual_services, @ref manual_events, @ref tutorial_renderer_opengl |
| **An engine programmer** who wants to know how it works inside, or change it | @ref architecture, starting with modules and threading | @ref manual_ticking, @ref arch_threading, @ref arch_modules, and the API reference |
| **Building editor tools**: panels, asset editors, viewport tools | @ref editor_manual_extensions for C# editor extensions | @ref tutorial_editor_tool, @ref editor_extensions_cpp for the native side |

Everyone benefits from @ref start_what_is_toast, a ten-minute read on what's
in the core, what isn't, and why.

## What's on this site

@dot
digraph sitemap {
  rankdir=TB; nodesep=0.12; ranksep=0.3;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=11, height=0.35, margin="0.12,0.06"];
  edge [color="#666666", arrowhead=none];
  home [label="Toast Engine", color="#E5322D"];
  gs   [label="Getting started", URL="\ref getting_started"];
  man  [label="Manual", URL="\ref manual"];
  lua  [label="Scripting", URL="\ref scripting"];
  ed   [label="The editor", URL="\ref editor_manual"];
  tut  [label="Tutorials", URL="\ref tutorials"];
  arch [label="Architecture", URL="\ref architecture"];
  tool [label="Tools", URL="\ref tools"];
  home -> gs; home -> man; home -> lua; home -> ed;
  home -> tut; home -> arch; home -> tool;
}
@enddot

| Section | What's in it |
|---|---|
| @subpage getting_started | Install and build, a tour of the editor, then one short page per engine system with the calls you need on day one and links to the in-depth pages |
| @subpage manual | One page per engine system, from nodes and ticking to assets, settings and logging. What each is for, how to use it, every option and default |
| @subpage api_scripting | Lua in Toast Engine: the script lifecycle; working with nodes and events; Inspector variables; debugging; the full Lua API reference |
| @subpage editor_manual | The editor, panel by panel, and how to extend it with C# and C++ extensions |
| @subpage tutorials | Whole games (Coin Rush, Pong, Tetris), then longer build-it-yourself guides in C++: a game project, an engine extension, asset and node types, editor tools, renderers for four graphics APIs, input and physics systems, shipping |
| @subpage architecture | How the engine and editor work inside: modules and loading, threading, the event bus, the asset pipeline, reflection, the C API, run modes |
| @subpage api_tools | The build system and its xmake rules, the asset packer, the log server, the reflection generator, and debugging aids |
| @subpage contributing_docs | How these docs are written and checked, for anyone sending changes |

The API reference (**Classes** and **Files** in the sidebar) is
generated from the headers. Every page above links into it where it
mentions a type or function.

## Where things stand

Toast Engine is in active use and changes quickly. It runs on Windows and Linux.
Releases of the SDK and the editor are published from the
[nullptr-studios/toast-engine](https://github.com/nullptr-studios/toast-engine)
repository on GitHub. The engine and the editor are both MIT licensed, so you
can use them in anything, commercial games included, as long as the license
text stays with the code.

Found a bug or a hole in these docs? **Help > Report Bug** in the editor
opens our project board on GitHub, and the editor's F1 key brings you back
here.

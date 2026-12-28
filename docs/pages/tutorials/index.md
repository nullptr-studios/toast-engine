@page tutorials Tutorials

@tableofcontents

Each tutorial builds one working thing from an empty folder, step by step, and
ends with it running in the editor. The code for every one of them lives in
`docs/examples/` in the engine repository, and CI builds it against the SDK on
every change, so what you read here compiles.

They assume you've read @ref getting_started. At the least you need the editor and an
SDK installed (@ref start_install) and know what a node and a script are
(@ref start_nodes, @ref start_scripting).

To run what you've made, press **F5** to play inside the editor or **F6** to play
in a separate window. The renderers of tutorial 9 only show up with F6.
@ref editor_manual_play explains the difference.

There are two kinds. The first three are whole games, built from nodes and
scripts on top of extensions that already exist: start there if you want to make
something playable. The rest each build one piece of the engine or the editor in C++, from a node
type up to a whole renderer.

## Which one do I want?

If you know what you're trying to make, this table points you at the tutorial
that shows it. The rest of the page lists them in reading order.

| I want to... | Read |
|---|---|
| make a whole game, start to finish | @ref tutorial_coin_rush, @ref tutorial_pong, @ref tutorial_tetris |
| understand what's in a project folder and what the editor does with it | @ref tutorial_game_project |
| write C++ that runs every frame, and call it from Lua | @ref tutorial_engine_extension |
| load my own file format and import it from a source file | @ref tutorial_asset_type |
| make a new kind of node with its own inspector fields | @ref tutorial_node_type |
| give a scene object behavior without C++ | @ref tutorial_lua_object |
| share one system between several extensions and scripts | @ref tutorial_extension |
| add a panel or viewport tool to the editor | @ref tutorial_editor_tool, @ref tutorial_editor_ui |
| draw things myself | @ref tutorial_renderer_opengl and its variants |
| read keys and gamepads, move bodies, collide | @ref tutorial_input, @ref tutorial_physics |
| get a folder I can send to someone | @ref tutorial_shipping |

## Make a game

Three complete games, smallest idea first. Each one starts from an empty
project and ends with something you can hand to a friend.

- @subpage tutorial_coin_rush
  Collect every coin before the timer runs out. No C++ at all: it's built from
  nodes that existing extensions provide plus Lua for the rules. It ends with a
  shipped build.
- @subpage tutorial_pong
  Two paddles and a ball. It borrows the renderer from @ref tutorial_renderer_editor
  and the input system from @ref tutorial_input, and spends its time on the
  game: fixed-step movement, bounce math, a computer opponent.
- @subpage tutorial_tetris
  Falling pieces on a grid. The board is a C++ node because it's mostly array
  work; the scoring and the speed-ups are Lua.

## Projects, extensions and assets

These six are the core of working with Toast Engine. Do them in order the first time:
each one uses something the previous one explained.

1. @subpage tutorial_game_project
   Builds an empty game project through the editor's New project dialog and
   then takes every file it wrote apart: the `.toast` manifest, `config/`,
   `assets/`, the game's own C++ in `lib/`, and the `.toast/` cache. You need an
   installed editor and SDK.
2. @subpage tutorial_engine_extension
   Writes an extension by hand, file by file, with no template: a frame hitch
   detector with Lua functions that survives a hot reload. You need a C++
   compiler and xmake (the same ones the engine build uses).
3. @subpage tutorial_asset_type
   Adds a color palette asset: its own `.cpal` file format, an importer for
   Lospec `.hex` files, a thumbnail in the asset browser, hot reload, and Lua
   methods. Builds on tutorial 2.
4. @subpage tutorial_node_type
   Makes a `Follower` node that walks towards a target: reflected fields with
   units and ranges, a node reference, a signal, an inspector button, an
   inspector warning, tick dependencies plus debug drawing. Builds on tutorial 2.
5. @subpage tutorial_lua_object
   Scripts a sentry in Lua that patrols a route, spots the player in a view
   cone, chases it, then gives up. Along the way: a small state machine,
   inspector variables in groups, signals wired in the editor, hot reload. Uses the
   project from tutorial 1. No C++.
6. @subpage tutorial_extension
   Builds a score keeper that other extensions and scripts share: a service
   interface, two events (also visible in Lua), a settings group with change
   callbacks, and a `score` console command with completion. Builds on
   tutorial 2; its Lua half plugs into the project from tutorial 5.

## The editor

7. @subpage tutorial_editor_tool
   A C# editor extension that adds a tool window and talks to the engine.
8. @subpage tutorial_editor_ui
   How to make that tool feel like the rest of the editor.

## Rendering

9. @subpage tutorial_renderer_opengl
   A renderer from an empty extension, in OpenGL.
   - @subpage tutorial_renderer_vulkan, the same renderer in Vulkan.
   - @subpage tutorial_renderer_dx12, the same renderer in DirectX 12.
   - @subpage tutorial_renderer_software, a software renderer.
   - @subpage tutorial_renderer_cuda, that software renderer on CUDA.
10. @subpage tutorial_renderer_editor
    Putting your renderer inside the editor's viewport.

## Gameplay systems and shipping

11. @subpage tutorial_input
    An input system as an extension.
12. @subpage tutorial_physics
    A physics system as an extension.
13. @subpage tutorial_shipping
    Packaging a game and running it in the player.

## How the examples are laid out

Every C++ tutorial's project is an ordinary extension folder, shaped like the
extension template (@ref tutorial_engine_extension explains each file):

```
docs/examples/<name>/
  <name>.toast      the manifest
  xmake.lua         the build, one target with the toast.extension rule
  src/<namespace>/  the code
  assets/           optional; mounted at core://<Name>/ while it's loaded
```

To build one yourself, point `TOAST_SDK` at your SDK and run xmake in its
folder. To build them all the way CI does, from the engine root:

```powershell
xmake docs -P docs/xmake examples                 # every example
xmake docs -P docs/xmake examples node_type       # just one
```

The game projects (`game_project`, `pong`, `tetris`) are shaped differently: no
`xmake.lua` at the root, a `.toast` project manifest, and their C++ in `lib/`,
which the editor builds when you open the project. The examples runner spots
that shape and builds `lib/` instead, folder dependencies included.

@page tutorial_tetris_setup 1. The project and its extensions

@tableofcontents

A new Toast Engine project has no renderer and no input. You pick those as
extensions, and for this game we pick the two smallest ones in the engine
repository. This page makes the project, points it at them, and checks that
both load.

## Make the project

1. Start the editor and click **New project** in the start window.
2. Name it `Tetris`. The folder becomes `tetris`, the C++ namespace and the Lua
   table `tetris`, and the id `com.game.tetris`.
3. Click **Create**. The editor builds the empty game code in `lib/` and opens
   the project.

@ref tutorial_game_project goes through every file the dialog writes. Two of
them matter today: `tetris.toast`, the manifest, and `lib/`, where the board's
C++ goes on the next page.

## Add the two extensions

Copy `docs/examples/renderer_editor` and `docs/examples/input` from the engine
repository so they sit next to your project folder:

```
Documents/
  input/              Mini Input
  renderer_editor/    the OpenGL renderer, editor variant
  tetris/             your project
```

Then open `tetris.toast` in a text editor and fill in `dependencies`. The
finished manifest looks like this:

@include tetris/tetris.toast

A dependency is a git URL or a folder, and a folder is relative to the `.toast`
file, so `../input` is the copy you just made. An absolute path works as well;
use forward slashes on Windows so you don't have to escape anything in TOML.
You can also leave the two folders where they are in your engine checkout and
point at them there. The engine builds each dependency in its own folder, so
that's fine; copying them just keeps the project self-contained.

The `[Metadata]` table is only for the editor: the card color and the
[Lucide](https://lucide.dev/icons/) icon on the Extensions page, and the line of
text under the name.

Save, close the project to the start window, and open it again. Dependencies
are read when a project opens, not while it's open.

### What you get from each

| Extension | Namespace | What this game uses |
|---|---|---|
| Docs OpenGL Renderer (editor) | `edr` | `Camera`, where the picture is taken from, and `Cube`, a one-meter cube with a `color`. It draws in the editor's viewport and in the game's window |
| Mini Input | `minput` | Named actions bound to keys, read from Lua with `minput.down()`, `minput.pressed()` and `minput.axis()` |

That's the whole toolkit. Every visible thing in the game is a colored cube:
the walls, each of the 200 cells, the preview, even the digits of the score.
There's no text and no texture anywhere, which turns out to suit the genre.

`renderer_editor` and its sibling `renderer_opengl` share a design, but only
the editor variant draws in the editor's viewport, so that's the one we want.
Its node types are saved by full name (`edr::Cube`) in scenes, so pick it before
you build anything. It finds the editor SDK headers through `TOAST_EDITOR_SDK`,
which the editor sets when it starts; without them the viewport stays empty and
you have to play with F6, which opens the game in its own window. @ref tutorial_pong_setup has the
longer version of this, with a comparison table.

## Load order

When the project opens, the engine builds and loads the dependencies first and
the game's own `lib/` last:

@dot
digraph tetris_load {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [fontname=Helvetica, fontsize=9, color="#888888", fontcolor="#aaaaaa"];
  input  [label="Mini Input\ncom.toast.docs.input\norder 10"];
  render [label="Docs OpenGL Renderer (editor)\ncom.toast.docs.renderer_editor\norder 0"];
  game   [label="Tetris\ncom.game.tetris (lib/)\norder 100, after_dependencies", color="#E5322D"];
  input -> game [label="dependency"];
  render -> game [label="dependency"];
  input -> render [style=dashed, label="loads first:\nhigher order"];
}
@enddot

For this game the order only matters in one place. The board creates cubes by
type name when the game starts, `"edr::Cube"`, and that name has to be
registered by then. It always is: a dependency loads before anything that
depends on it, and a scene only starts once every extension is up.

The first open is slow. The renderer pulls SDL3 through xmake and compiles it,
and both extensions build from scratch. After that, only what changed is
rebuilt.

@image html tutorial_tetris_loading.svg "The loading screen partway through the first open. Mini Input is done, the renderer has just compiled and linked (1), and Tetris itself is next (2)"

## Check it

Open **Toast Engine > Extensions**. You should see two cards, Docs OpenGL
Renderer (editor) and Mini Input. Tetris isn't one of them: the page lists what
the project depends on, and the game's own library is part of the project.
The **Logs**
panel ends with "Tetris is starting", which is the one line the game's
`init` in `lib/src/game_extension.cpp` prints.

@image html tutorial_tetris_extensions.svg "Extensions lists the two dependencies: the renderer (1) and Mini Input (2). Tetris itself gets no card"

Last, open the Hierarchy's **Add** menu in any scene: **Camera** and **Cube**
should be in the list. If they are, you're ready.

If something's missing, the log says why. The usual suspects are a path in
`dependencies` that points at the `.toast` file instead of its folder, or
`libsdl3` failing to download on the first build. @ref tutorial_pong_setup has
a table of the messages and their fixes; they're the same for this project.

\warning The dialog's `.gitignore` doesn't list `saveData/`, `lib/build/` or
`lib/.xmake/`. Add them before your first commit. The example project's
`.gitignore` has them.

Next: @ref tutorial_tetris_board

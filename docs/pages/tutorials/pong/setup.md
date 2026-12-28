@page tutorial_pong_setup 1. The project and its extensions

@tableofcontents

A fresh Toast Engine project can't draw anything or read a key. That's not an
oversight: the renderer and the input system are extensions you choose, and
for Pong we choose the two smallest ones there are. This page makes the
project, points it at them, and checks they load.

## Make the project

1. Start the editor and click **New project** in the start window.
2. Name it `Pong`. The folder becomes `pong`, the C++ namespace and Lua table
   `pong`, and the id `com.game.pong`.
3. Click **Create**. The editor builds the empty game code in `lib/` and opens
   the project.

@ref tutorial_game_project takes every file the dialog writes apart, if you
want to know what you just got. For now the two that matter are `pong.toast`,
the manifest, and `lib/`, which stays as the dialog wrote it until page 4.

## Point it at the two extensions

Open `pong.toast` in a text editor. The finished one looks like this:

@include pong/pong.toast

The `dependencies` list is what changed. Each entry is a git URL or a folder,
and a folder can be absolute or relative to the `.toast` file. Copy the two
folders, `docs/examples/renderer_editor` and `docs/examples/input` from the
engine repository, next to your project folder, so the three sit side by side:

```
Documents/
  input/              Mini Input
  renderer_editor/    the OpenGL renderer, editor variant
  pong/               your project; pong.toast says "../input", "../renderer_editor"
```

Then the manifest can say `../renderer_editor` and `../input`, exactly like the
example's. An absolute path works too (forward slashes are fine on Windows and
save you escaping backslashes in TOML), so you could also point straight at the
folders in your engine checkout. We copy them because then the project and its
two extensions travel together, and editing the renderer for this game can't
break the tutorial copy.

Save, then reopen the project (close it to the start window and open it again).
The engine reads dependencies only when a project opens.

### What each one brings

| Extension | Folder | Namespace | What Pong uses from it |
|---|---|---|---|
| Docs OpenGL Renderer (editor) | `renderer_editor` | `edr` | The `Camera` node (where the picture is taken from) and the `Cube` node (a unit cube with a color). It draws in the editor's viewport and in the game's own window |
| Mini Input | `input` | `minput` | Named actions bound to keys, read from Lua as `minput.axis()`, `minput.pressed()`, and bound with `minput.bind()` |

That's the whole engine-side toolkit for this game. There are no meshes, no
lights to place, no materials and no physics bodies: every visible thing is a
colored box, and the ball does its own collision in page 4.

### Why the editor variant of the renderer

`docs/examples/` has two OpenGL renderers with the same two node types. They
differ in where they can draw:

| | `renderer_opengl` (tutorial 9) | `renderer_editor` (tutorial 10) |
|---|---|---|
| Node types | `glr::Camera`, `glr::Cube` | `edr::Camera`, `edr::Cube` |
| Draws in the player (F6) and a shipped game | Yes | Yes |
| Draws in the editor's viewport (edit mode and Play) | No: the viewport says "This project does not have a renderer" | Yes, when it was built with the editor SDK headers |

We want to press F5 and play in the viewport, so `renderer_editor` it is.
Pick before you build the scene: a `.tnode` stores the full type name of every
node (`edr::Cube`), so a scene made with one renderer shows up as unknown node
types with the other.

\note `renderer_editor` gets the editor SDK headers from `TOAST_EDITOR_SDK`,
which the editor sets when it starts, so inside the editor there's nothing to
do. Built from a terminal that never saw the editor, it still builds and still
works in the player, but the viewport stays empty. @ref tutorial_renderer_editor
has the details. If
you're stuck without the headers, press F6 wherever this tutorial says F5. The
game then opens in the player (@ref manual_player) and works the same.

## What happens when the project opens

The engine resolves the dependencies, builds each one with xmake if it changed,
and loads them in order, with the game itself last:

@dot
digraph pong_load {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [fontname=Helvetica, fontsize=9, color="#888888", fontcolor="#aaaaaa"];
  input  [label="Mini Input\ncom.toast.docs.input\norder 10"];
  render [label="Docs OpenGL Renderer (editor)\ncom.toast.docs.renderer_editor\norder 0"];
  game   [label="Pong\ncom.game.pong (lib/)\norder 100, after_dependencies", color="#E5322D"];
  input -> game [label="dependency"];
  render -> game [label="dependency"];
  input -> render [style=dashed, label="loads first:\nhigher order"];
}
@enddot

A dependency always loads before whatever depends on it. Between two
extensions that don't depend on each other, the higher `order` goes first, so
Mini Input (10) loads before the renderer (0). `after_dependencies = true`
pushes the game past everything else that doesn't depend on it. None of that
ordering matters much for Pong, but it's the reason a game's `init` can count
on every system it uses being up.

The first open takes a while: the renderer pulls in SDL3 through xmake and
compiles it, and both extensions build from scratch. The loading screen shows a
compile row per extension. Later opens only rebuild what changed.

@image html tutorial_pong_loading.svg "The first open of Pong, compiling Mini Input"

## Check that everything loaded

Two places tell you.

**Toast Engine > Extensions** lists two cards: Docs OpenGL Renderer (editor)
(orange, a monitor) and Mini Input (green, a keyboard). The colors and icons
come from each manifest's `[Metadata]`. Pong doesn't get a card even though its
manifest has a `[Metadata]` block too: the page lists what the project depends
on, and the game's own library is part of the project.

@image html tutorial_pong_extensions.svg "The Extensions page for Pong: the renderer card (1) expanded, with its Local folder line (2) pointing at the folder it builds from, and Mini Input (3)"

The **Logs** panel shows them loading, and the last lines from the extension
manager should be Pong's: "Pong is starting", from the `init` in
`lib/src/game_extension.cpp`.

Then open the **Add** menu in the Hierarchy (any scene will do; make one in
the next page if you have none). The renderer's two types, **Camera** with a
purple camera icon and **Cube** with an orange box, are in the list. If they
are, the project is ready.

### When it doesn't load

| What you see | Why | Fix |
|---|---|---|
| `... has no manifest (a .toast file with an `id`)` in the log | A path in `dependencies` doesn't point at the extension's folder | Check the path; it's the folder that holds `renderer_editor.toast`, not the `.toast` file itself |
| `Docs OpenGL Renderer (editor): build failed, see the log` | The renderer didn't compile. Most often xmake couldn't fetch `libsdl3` | Read the xmake lines above it; build the folder by hand as @ref tutorial_game_project shows for `lib/` |
| No Camera or Cube in the Add menu | The renderer isn't loaded | The Extensions page shows whether it's there, and the log says why not |
| The viewport says "This project does not have a renderer" | The renderer was built without the editor headers | See the note above, or play with F6 |

\warning The dialog's `.gitignore` doesn't ignore `saveData/`, `lib/build/`
or `lib/.xmake/`. Add them before your first commit. The example's
`.gitignore` already has them.

Next: @ref tutorial_pong_court

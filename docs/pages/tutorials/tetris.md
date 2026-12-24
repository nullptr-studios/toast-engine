@page tutorial_tetris Make a game: Tetris

@tableofcontents

A falling-block game looks like it's all about the pieces, but most of the work
is bookkeeping on a grid of 200 numbers. Which cells are full. Whether a piece
fits where you want to put it. Which rows are complete, and how the rest of the
stack drops when they go. That makes it a very good second game: Pong taught
movement and collision, this one teaches data that drives what's on screen.

@image html tutorial_tetris_finished.svg "Tetris playing in the editor's viewport, with the next piece, score, level and lines on the right"

We build it on the two small extensions @ref tutorial_pong uses, a renderer
that draws colored cubes and a keyboard-only input system. The board is one
C++ node, because shuffling arrays is what C++ is good at and the board has a
lot of it. The controls and the rules are two Lua scripts, because that's where
you'll want to tune things while you play.

## The pages

| Step | Page | You end up with |
|---|---|---|
| 1 | @subpage tutorial_tetris_setup | A game project that loads the tutorial renderer and Mini Input from their folders |
| 2 | @subpage tutorial_tetris_board | The well, and a `Board` node that keeps the grid as data and draws it with a pool of 200 cubes |
| 3 | @subpage tutorial_tetris_pieces | Seven pieces dealt from a shuffled bag, moving and turning with the keyboard, kicked off the walls when they need it |
| 4 | @subpage tutorial_tetris_falling | Gravity in fixed steps, a lock delay you can slide pieces under, full rows that flash and vanish, and a game over |
| 5 | @subpage tutorial_tetris_rules | Score, levels that speed the game up, the next piece, digits made of cubes, and a restart key |
| 6 | @subpage tutorial_tetris_polish | The ghost piece, the numbers that decide how the game feels, and where to go from here |

From page 2 on, every page ends with something you can press F5 on. The finished project is
`docs/examples/tetris/` in the engine repository, and CI builds its C++ against
the SDK on every change.

## The finished scene

This is `well.tnode` once it's done. The parts drawn dim don't exist in the
file: the board and the rules script create them when the game starts, so the
scene you edit stays small.

@dot
digraph tetris_scene {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [color="#888888"];
  root   [label="Tetris\nNode3D  +  game.lua", color="#E5322D"];
  cam    [label="Camera\nedr::Camera"];
  well   [label="Well, Left Wall,\nRight Wall, Floor\nedr::Cube"];
  board  [label="Board\ntetris::Board (our C++)\n+  controls.lua", color="#E5322D"];
  cells  [label="Cell x 200\nedr::Cube\n(made by the board)", fillcolor="#1e1e1e", fontcolor="#999999"];
  next   [label="Next\nNode3D"];
  nbox   [label="Next Box\nedr::Cube"];
  npip   [label="Cube x 4\n(made by game.lua)", fillcolor="#1e1e1e", fontcolor="#999999"];
  score  [label="Score, Level, Lines\nNode3D"];
  seg    [label="Segment x 42, 14, 21\nedr::Cube\n(made by game.lua)", fillcolor="#1e1e1e", fontcolor="#999999"];
  root -> cam; root -> well; root -> board; board -> cells;
  root -> next; next -> npip; root -> nbox;
  root -> score; score -> seg;
}
@enddot

And this is one frame of play. The interesting part is the middle: the
scripts never touch the grid. They ask the board to do things, and the board
does them on its own schedule.

@htmlonly
<pre class="mermaid">
sequenceDiagram
  participant In as Mini Input
  participant C as Board's controls.lua
  participant G as Tetris (game.lua)
  participant B as Board (C++)
  participant R as Renderer
  Note over In: extensions earlyTick
  In->>In: keys held -> actions down/pressed
  Note over C,G: tick waves, on worker threads
  C->>In: minput.axis("piece_left", "piece_right")
  C->>B: self:move(-1), queued, not done yet
  G->>B: read next_piece, redraw the preview if it changed
  Note over B: fixed steps, after every tick, 0 to n per frame
  B->>B: run the queue, gravity, lock timer, line check
  B-->>G: piece_locked(soft, hard), lines_cleared(n), game_over()
  G->>G: score, level, board.gravity, digits
  B->>B: paint(): recolor or hide the cubes that changed
  Note over R: extensions tick
  R->>R: draw every enabled Cube from the Camera
</pre>
@endhtmlonly

That shape, scripts asking and a C++ node deciding in its fixed step, is the
same one Pong's ball used. Here it carries more weight, because the board has
five different requests and they all touch the same array.

## Before you start

You need the editor and an SDK installed (@ref start_install), with the same
C++ compiler and xmake the SDK was built with, because the game has C++ in
`lib/` that the editor compiles when the project opens. You also need the
engine repository, for the two extensions in `docs/examples/`:
`renderer_editor`, the OpenGL renderer that can draw in the editor's viewport
(@ref tutorial_renderer_editor), and `input`, called Mini Input
(@ref tutorial_input). You don't have to have done those tutorials.

If you've done @ref tutorial_pong, page 1 will be familiar and you can skim it.
If you haven't, that's fine too: this tutorial explains everything it uses, but
it goes faster over the parts Pong spends time on, like why the camera sits
where it does. @ref start_scripting and @ref start_cpp_nodes cover what a
script and a node class are, which we take as known.

Next: @ref tutorial_tetris_setup

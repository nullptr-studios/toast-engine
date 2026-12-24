@page tutorial_pong Make a game: Pong

@tableofcontents

Pong is two paddles, a ball and a score. It's also a surprisingly complete
little game: a level, a camera, input for two players, movement at a fixed rate,
collision you write yourself, rules, a score display, a computer opponent and a
restart. Over six short pages you'll build all of it, starting from an empty
project and ending with a match to five you can play in the editor's viewport.

@image html tutorial_pong_finished.svg "Pong playing in the editor's viewport"

We don't pull in a big renderer or a physics engine for this. The game stands
on two small extensions you can read in an evening, both written in earlier
tutorials, and everything else is ours: one C++ node for the ball and two Lua
scripts for the paddles and the rules. That's on purpose. In a game this size,
nothing should be a black box.

## What you'll build, page by page

| Step | Page | You end up with |
|---|---|---|
| 1 | @subpage tutorial_pong_setup | A game project that loads the tutorial renderer and Mini Input from their folders |
| 2 | @subpage tutorial_pong_court | Walls, a net, two paddles and a camera, set as the start scene |
| 3 | @subpage tutorial_pong_paddles | Paddles that move with W/S and the arrow keys |
| 4 | @subpage tutorial_pong_ball | A `Ball` node in C++ that moves in fixed steps and bounces off walls and paddles |
| 5 | @subpage tutorial_pong_match | Points, a score display, a winner at five, and space to play again |
| 6 | @subpage tutorial_pong_opponent | A computer player on the right, and where to take the game next |

Each page ends with something you can press F5 on. The finished project is
`docs/examples/pong/` in the engine repository, and CI builds its C++ against
the SDK on every change.

## The finished scene

It helps to see the end before the start. This is the node tree of
`court.tnode` after step 6, with each node's type and script. Everything sits
directly under the root, and the root sits at the origin; page 2 explains why
that matters.

@dot
digraph pong_scene {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [color="#888888"];
  root   [label="Pong\nNode3D  +  match.lua", color="#E5322D"];
  cam    [label="Camera\nedr::Camera"];
  top    [label="Top Wall, Bottom Wall\nedr::Cube"];
  net    [label="Net\nedr::Cube"];
  left   [label="Left Paddle\nedr::Cube  +  paddle.lua"];
  right  [label="Right Paddle\nedr::Cube  +  paddle.lua (ai)"];
  ball   [label="Ball\npong::Ball (our C++)", color="#E5322D"];
  look   [label="Look\nedr::Cube", fillcolor="#1e1e1e"];
  ls     [label="LeftScore\nNode3D"];
  rs     [label="RightScore\nNode3D"];
  lpip   [label="Pip x 5\nedr::Cube", fillcolor="#1e1e1e"];
  rpip   [label="Pip x 5\nedr::Cube", fillcolor="#1e1e1e"];
  root -> cam; root -> top; root -> net; root -> left; root -> right;
  root -> ball; ball -> look;
  root -> ls; ls -> lpip;
  root -> rs; rs -> rpip;
}
@enddot

And this is how the pieces talk once it's running. Read it top to bottom as
one frame:

@htmlonly
<pre class="mermaid">
sequenceDiagram
  participant In as Mini Input
  participant P as Paddles (paddle.lua)
  participant M as Pong (match.lua)
  participant B as Ball (C++)
  participant R as Renderer
  Note over In: extensions earlyTick
  In->>In: keys held -> actions down/pressed
  Note over P,M: tick waves, on worker threads
  P->>In: minput.axis("left_down", "left_up")
  P->>B: (AI) read ball.position, ball.velocity
  M->>B: ball:serve(1), when the serve timer runs out
  Note over B: fixed steps, after every tick, 0 to n per frame
  B->>B: move, bounce off walls and paddles
  B-->>M: scored:fire(1), when the ball is out
  M->>M: onScored: count, light pips, next serve or game over
  Note over B: lateTick
  B->>B: position = blend of the last two steps
  Note over R: extensions tick
  R->>R: draw every Cube from the Camera
</pre>
@endhtmlonly

Nothing in there is special to Pong. Scripts read input in `tick`, a C++ node
does the physics-like work in `fixedTick`, a signal carries "something
happened" back to the rules, and the renderer draws whatever the tree looks like
at the end of the frame. Tetris, a platformer or a top-down shooter are built
from the same parts.

## Before you start

You need:

- The editor and an SDK, installed and selected (@ref start_install).
- A C++ compiler and xmake, the same ones the SDK was built with. Page 4 adds
  C++ to the game, and the editor compiles it when the project opens.
- The engine repository, for the two extensions in `docs/examples/`:
  `renderer_editor` (the OpenGL renderer from @ref tutorial_renderer_opengl,
  with the editor viewport support from @ref tutorial_renderer_editor) and
  `input` (Mini Input, from @ref tutorial_input). You don't have to have done
  those tutorials. It's enough to know that one draws cubes and the other turns
  keys into named actions.
- A toast-editor build or editor SDK where the renderer can find its headers,
  so the game shows up in the editor's viewport (page 1 explains).

It helps to have read @ref start_scripting and @ref start_cpp_nodes, because
we won't explain what a script or a node class is. @ref tutorial_coin_rush is the other "whole game" walkthrough; it
uses the big extensions (mafia-voxels, mafia-physics, mafia-ui) and no C++
at all, so the two make a good pair.

Next: @ref tutorial_pong_setup

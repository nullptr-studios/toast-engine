@page tutorial_pong_match 5. Points, score and restart

@tableofcontents

The ball bounces and goes out, and nothing cares. This page turns `match.lua`
into the rules: it serves, hears about every point through the ball's
`scored` signal, shows the score, declares a winner at five, and starts again
when someone presses space.

## The match as a state machine

A match is always in one of three states, and what `tick` does depends on
which:

@htmlonly
<pre class="mermaid">
stateDiagram-v2
  direction LR
  [*] --> waiting
  waiting --> serving: begin, in play mode
  serving --> playing: serve_delay ran out
  playing --> serving: scored, nobody at 5 yet
  playing --> over: scored, someone at 5
  over --> serving: space, scores back to 0
</pre>
@endhtmlonly

`waiting` is where the script starts, and where it stays in the editor (or
when there's no ball to play with): `tick` ignores it. `serving` counts down a
short pause so players see the ball coming, then serves. `playing` does nothing at all in `tick`: the ball does the work, and
the next change comes from its signal. `over` blinks the winner's score and
waits for space.

## The variables

The final `match.lua` starts like this:

@snippet pong/assets/scripts/match.lua vars

`ball` is the slot from the last page. `points_to_win` and `serve_delay` are
for tuning. The last three are marked `---@readonly`: the Inspector shows them
grayed out, so nobody edits them, but you can watch them change while you play.
Select `Pong` during a match and its script card is a perfectly good debug
display of the score and the state.

@image html tutorial_pong_match_card.svg "The match card on court during play. The scores and State (1) are grayed out because the script owns them; here the AI is up 4 to 0"

## begin: look things up, then start

@snippet pong/assets/scripts/match.lua begin

The function has two halves, and the `playMode()` check is the line between
them. Above it: finding the two rows of score pips (next section). That's a
lookup, it changes nothing, and it's fine in the editor. Below it: everything
that changes something. Binding keys, connecting to the ball, and above all
recoloring the pips, which would change the scene you're editing and get
saved into it the next time you press Ctrl+S.

`self.ball.scored:connect(self, "onScored")` connects the ball's C++ signal to
a function in this script. A reflected signal shows up as a field on any handle
to the node, and `connect(target, name)` calls `target:name(...)` with the
signal's arguments every time it fires. Connections made from Lua aren't saved
anywhere, so they're made again in `begin` on every play, which is what you
want.

\note You can make the same connection in the editor instead: select `Ball`,
open the **Signals** tab, right-click `scored`, **Add connection**, pick `Pong`
and `onScored`, and drag the signal's argument onto the function's `player`
parameter. That connection is saved in the scene. We connect from code here
because the rules script already needs a handle to the ball, and one line is
easier to show in a tutorial than a dialog. @ref scripting_events compares the
two.

## Serving and waiting

@snippet pong/assets/scripts/match.lua flow

`newMatch` resets the scores and picks a random side for the first serve
(`math.random(2)` is 1 or 2). `serveAfterDelay` only sets up the countdown;
`tick` does the counting and calls `self.ball:serve(...)` when it runs out.

That call is a reflected C++ method called from Lua. It runs right away, on
the worker thread that's running this tick, which is exactly why `Ball::serve`
only writes down the request (page 4 has the reasoning). From Lua's side it's
just a method call.

In the `over` state, `tick` calls `showScore()` every frame so the blink keeps
going, and checks `minput.pressed("restart")`. `pressed` is true on the one
frame the key went down, so holding space restarts once, not every frame.

## Counting a point

@snippet pong/assets/scripts/match.lua scored

The ball fires `scored` from its `fixedTick`. So `onScored` runs on the main
thread, during the fixed steps, after every node's `tick` for this frame has
finished. That's why it can change `state`, the scores and the pip colors
without any care: nothing else is running. `print` goes to the engine log at
info level on the `Lua` channel, so the Logs panel doubles as a match report:

```
1 - 0
1 - 1
2 - 1
...
5 - 3
Left wins. Space to play again
```

Here's everything that talks to everything else, now that the rules are in:

@dot
digraph pong_wiring {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [fontname=Helvetica, fontsize=9, color="#888888", fontcolor="#aaaaaa"];
  input  [label="Mini Input\n(extension)"];
  match  [label="Pong\nmatch.lua", color="#E5322D"];
  ball   [label="Ball\npong::Ball (C++)", color="#E5322D"];
  left   [label="Left Paddle\npaddle.lua"];
  right  [label="Right Paddle\npaddle.lua"];
  pips   [label="Pips\nedr::Cube x 10"];
  match -> input  [label="bind (begin)"];
  left  -> input  [label="axis (tick)"];
  right -> input  [label="axis (tick)"];
  match -> input  [label="pressed(restart) (tick)", style=dashed];
  match -> ball   [label="serve() (tick)"];
  ball  -> match  [label="scored(player)\nsignal, fixed step", color="#E5322D", fontcolor="#E5322D", penwidth=2];
  ball  -> left   [label="reads position, scale\n(fixed step)", style=dashed];
  ball  -> right  [label="reads position, scale\n(fixed step)", style=dashed];
  match -> pips   [label="color (onScored, tick)"];
}
@enddot

Dashed edges only read. Notice that the paddles don't know the ball exists,
the ball doesn't know there are rules, and the rules don't know how the ball
moves. Each could be replaced without touching the others, and the one link
that goes "backwards", from the ball to the rules, is a signal.

## A score you can see

The obvious HUD is two numbers at the top of the screen. We can't draw them.
The tutorial renderer draws colored cubes and debug lines, nothing else: its
debug-draw service turns `Debug.drawText` into nothing at all (the comment on
`edr::DebugDraw` says so), and neither of our extensions draws UI. A real game
adds a UI extension for this; mafia-ui is what @ref tutorial_coin_rush_hud
uses, with data binds a script writes to.

So the score is lights: a row of five small cubes per player above the court,
lit one by one. It takes ten nodes and a dozen lines of Lua, it works with any
renderer that can draw a colored box, and it fits the look.

### The pip rows

Add two `Node3D`s under `Pong`, and five `Cube`s under each, all named `Pip`:

| Node | Type | Position | Scale | Color |
|---|---|---|---|---|
| LeftScore | Node3D | -4.8, 0, 7 | 1, 1, 1 | |
| LeftScore / Pip x 5 | Cube | x = 1.6, 0.8, 0, -0.8, -1.6 (in that order); y = z = 0 | 0.45, 0.45, 0.45 | 0.18, 0.18, 0.22 (dark) |
| RightScore | Node3D | 4.8, 0, 7 | 1, 1, 1 | |
| RightScore / Pip x 5 | Cube | x = -1.6, -0.8, 0, 0.8, 1.6 (in that order); y = z = 0 | 0.45, 0.45, 0.45 | 0.18, 0.18, 0.22 (dark) |

The pips' positions are relative to their row, which is the one place we break
the "everything directly under the root" rule. That's fine: nobody reads a
pip's position, the script only sets its color. The order matters, because
the script lights them in the order they appear in the Hierarchy. Both rows
fill from the net outwards.

@image html tutorial_pong_pips.svg "LeftScore and RightScore with five Pip children each, and the two rows of dark pips above the top wall"

### Lighting them

@snippet pong/assets/scripts/match.lua pips

`self:search("LeftScore/Pip")` returns every node that matches the path, as
node handles, depth first, so in Hierarchy order. The path is read from this
node down: a node called `Pip` under one called `LeftScore`. We look the pips
up once, in `begin`, and keep the handles; `search` walks the tree on every
call, which you don't want in a `tick`. Setting `pip.color` writes the Cube's
reflected `color` field, a `glm::vec4` in C++, so it takes a `vec4`.

`self:find("LeftScore"):getChildren()` would give you the same pips. A path
in `search` does it in one call and skips any other children the row might grow
later.

The blink uses `Time.uptime()`, seconds since the engine started, which keeps
running while the game is paused. `math.floor(uptime * 4) % 2` flips between 0
and 1 four times a second.

## Try it

Press **F5** and play a match against a friend, or against yourself with one
hand on each side. The first serve comes after a second. Each point lights a
pip and the next serve goes towards whoever lost it. At five, the winner's row
blinks and the log says who won; press space for a new match.

@image html tutorial_pong_match_over.svg "A match lost 0 to 5 against the AI: the Logs panel shows the last score and the restart hint (1), the ball sits just past the left goal line (2), and the right pips (3) are lit"

If nothing serves, the log will tell you which part is missing: "no Ball set,
nothing to play with" means the Ball slot on `Pong` is empty; "no
LeftScore/Pip nodes, the score won't show" means a row is missing or a node is
misnamed.

## The whole script

@include pong/assets/scripts/match.lua

Next: @ref tutorial_pong_opponent

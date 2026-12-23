@page tutorial_tetris_rules 5. Score, levels and the next piece

@tableofcontents

The board knows how pieces move. It doesn't know what a point is, when the game
should get faster, or that a player wants to see what's coming. That's the
rules, and they go in a Lua script on the root, `game.lua`, which you can
change while the game runs. It also draws the numbers on screen, which is more
interesting than it sounds when your renderer can only draw cubes.

## What the board tells the rules

The board has three signals, declared next to its methods:

@snippet tetris/lib/src/tetris/board.hpp signals

A signal is a member of type `signals::Signal<...>`; reflection finds it with no
attribute, the Inspector lists it on the **Signals** tab, and Lua can connect to
it. The board fires all three from `fixedTick`, once every node's `tick` is done.

Together with the two scripts, the wiring for the whole game looks like this:

@dot
digraph tetris_wiring {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [fontname=Helvetica, fontsize=9, color="#888888", fontcolor="#aaaaaa"];
  input  [label="Mini Input\n(extension)"];
  ctrl   [label="controls.lua\non Board"];
  game   [label="Tetris\ngame.lua", color="#E5322D"];
  board  [label="Board\ntetris::Board (C++)", color="#E5322D"];
  hud    [label="digits and preview\nedr::Cube x 81"];
  ctrl  -> input [label="bind (begin)\ndown, pressed, axis (tick)"];
  game  -> input [label="pressed(restart) (tick)", style=dashed];
  ctrl  -> board [label="move, rotate,\nsoftDrop, hardDrop"];
  game  -> board [label="restart(), gravity =\n(tick, signals)"];
  game  -> board [label="next_piece, pieceCells,\npieceColor (tick)", style=dashed];
  board -> game  [label="piece_locked(soft, hard)\nlines_cleared(n)\ngame_over()", color="#E5322D", fontcolor="#E5322D", penwidth=2];
  game  -> hud   [label="position, color"];
}
@enddot

Dashed edges only read. The one edge that goes from the board back to the
rules is made of signals, so the board doesn't know `game.lua` exists. You
could replace the rules with a completely different game mode, a 40-line
sprint against the clock say, without touching any C++.

## The rules, in numbers

A point system is a design choice, and ours is the one most of the genre has
settled on. Clearing rows with one piece is worth more the more rows you clear
at once, so stacking up for a four-row clear is a gamble that pays:

| Rows cleared by one piece | Points |
|---|---|
| 1 | 100 x level |
| 2 | 300 x level |
| 3 | 500 x level |
| 4 | 800 x level |
| Each row soft dropped | 1 |
| Each row hard dropped | 2 |

The level starts at `start_level` and goes up by one every ten rows. Each level
sets the board's `gravity` from a curve:

| Level | Seconds per row | `gravity` (rows/s) | Rows per fixed step |
|---|---|---|---|
| 1 | 1.00 | 1.0 | 0.02 |
| 2 | 0.79 | 1.3 | 0.02 |
| 3 | 0.62 | 1.6 | 0.03 |
| 4 | 0.47 | 2.1 | 0.04 |
| 5 | 0.36 | 2.8 | 0.05 |
| 6 | 0.26 | 3.8 | 0.06 |
| 7 | 0.19 | 5.3 | 0.09 |
| 8 | 0.13 | 7.4 | 0.12 |
| 9 | 0.094 | 10.7 | 0.18 |
| 10 | 0.064 | 15.6 | 0.26 |
| 11 | 0.043 | 23.3 | 0.39 |
| 12 | 0.028 | 35.4 | 0.59 |
| 13 | 0.018 | 55.1 | 0.92 |
| 14 | 0.011 | 87.4 | 1.46 |
| 15 | 0.0071 | 141.7 | 2.36 |

Past level 13 a piece moves more than a row per step and you're living on the
lock delay. By level 20 a piece hits the stack the step it appears. The curve
is the one published for the modern games, and it's in the script as a
one-liner, so you're welcome to replace it with a table of your own.

@snippet tetris/assets/scripts/game.lua rules

## Anchors for the display

Add five more nodes to `Tetris`. The four `Node3D`s are empty: they're places
for `game.lua` to build things under, and you can drag them around in the
editor to move the displays.

| Name | Type | Position | Scale | Other |
|---|---|---|---|---|
| Next | Node3D | 8, 0, 7.5 | 1, 1, 1 | |
| Next Box | Cube | 8, 0.6, 7.5 | 5.5, 0.1, 3.5 | **color** 0.07, 0.07, 0.09 |
| Score | Node3D | 8, 0, 2 | 1, 1, 1 | |
| Level | Node3D | 8, 0, -3 | 1, 1, 1 | |
| Lines | Node3D | 8, 0, -7.5 | 1, 1, 1 | |

`Next Box` is a dark panel behind the preview, like `Well` behind the board.

@image html tutorial_tetris_anchors.svg "The four anchors selected in the Hierarchy (1). The gizmo sits on the last one picked, Lines, at the bottom (2), and its position in the Inspector matches the table (3)"

## The rules script

Create `assets/scripts/game.lua` and attach it to `Tetris`, the root. Its
variables:

@snippet tetris/assets/scripts/game.lua vars

`board` is a node slot that only takes a `tetris::Board`: `tetris.Board` is the
type marker for our C++ type, and every reflected node type outside the
engine's own namespaces gets one in a Lua table named after its namespace. Drag
`Board` onto the slot. The last four are `---@readonly`. You can't edit them in
the Inspector, but you can watch them, which makes the script card a free debug
view of the game while you play.

### begin

@snippet tetris/assets/scripts/game.lua begin

The `playMode()` check is first, and here it guards more than a key binding.
`begin` is about to create 81 cubes, and in the editor they'd go into the
scene you're editing. The board made the same decision in C++ on page 2.

`self:find("Score")` looks up the anchor by name, starting from this node.
`anchor:create("edr::Cube")` makes a child of it, and the cube's position from
then on is relative to the anchor, which is why moving an anchor moves its
whole display. The renderer's type is written by name in one local,
`cube_type`, just as the board's `cell_type` is a field, so there's one line
to change if you swap renderers.

`begin` doesn't always run once per game. Save `game.lua` while the game is
playing and the engine reloads it and runs `begin` again on the new copy
(@ref scripting_overview_hot_reload). Two things in there would go wrong if
nobody had thought about it. The connections are fine: `connect` refuses a
connection that already exists (same target, same function), so the second run
doesn't make every row count twice. The cubes are the problem, since `create`
always makes a new node. `cubesUnder` handles that: it finds the cubes an
earlier run made under the anchor and reuses them, so a reload doesn't stack 81
new cubes on top of the old ones. It's the same habit as `unbind` before
`bind`: make setup safe to run again, and hot reload stops being something you
have to think about.

`Signal:connect(target, name)` calls `target:name(...)` with the signal's
arguments every time it fires. Passing `self` as the target works anywhere a
node is expected.

## Digits made of cubes

There's no text. The tutorial renderer draws colored cubes and debug lines,
and its `Debug.drawText` does nothing at all. So the numbers are seven-segment
digits, the kind on an alarm clock, with each segment a thin cube:

@htmlonly
<svg width="780" height="240" viewBox="0 0 780 240" xmlns="http://www.w3.org/2000/svg" font-family="Helvetica, Arial, sans-serif" font-size="12">
  <rect x="62" y="23" width="56" height="14" fill="#2a2a30" stroke="currentColor" stroke-opacity="0.25"/>
  <text x="90" y="16" text-anchor="middle" fill="#E5322D">a</text>
  <rect x="118" y="37" width="14" height="56" fill="#2a2a30" stroke="currentColor" stroke-opacity="0.25"/>
  <text x="145" y="69" text-anchor="middle" fill="#E5322D">b</text>
  <rect x="118" y="107" width="14" height="56" fill="#2a2a30" stroke="currentColor" stroke-opacity="0.25"/>
  <text x="145" y="139" text-anchor="middle" fill="#E5322D">c</text>
  <rect x="62" y="163" width="56" height="14" fill="#2a2a30" stroke="currentColor" stroke-opacity="0.25"/>
  <text x="90" y="194" text-anchor="middle" fill="#E5322D">d</text>
  <rect x="48" y="107" width="14" height="56" fill="#2a2a30" stroke="currentColor" stroke-opacity="0.25"/>
  <text x="35" y="139" text-anchor="middle" fill="#E5322D">e</text>
  <rect x="48" y="37" width="14" height="56" fill="#2a2a30" stroke="currentColor" stroke-opacity="0.25"/>
  <text x="35" y="69" text-anchor="middle" fill="#E5322D">f</text>
  <rect x="62" y="93" width="56" height="14" fill="#2a2a30" stroke="currentColor" stroke-opacity="0.25"/>
  <text x="90" y="88" text-anchor="middle" fill="#E5322D">g</text>
  <text x="90" y="214" text-anchor="middle" fill="currentColor">segment names</text>
  <rect x="232" y="23" width="56" height="14" fill="#f2f2e6" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="288" y="37" width="14" height="56" fill="#f2f2e6" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="288" y="107" width="14" height="56" fill="#f2f2e6" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="232" y="163" width="56" height="14" fill="#f2f2e6" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="218" y="107" width="14" height="56" fill="#2a2a30" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="218" y="37" width="14" height="56" fill="#2a2a30" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="232" y="93" width="56" height="14" fill="#f2f2e6" stroke="currentColor" stroke-opacity="0.25"/>
  <text x="260" y="214" text-anchor="middle" fill="currentColor">3 = "abcdg"</text>
  <rect x="362" y="23" width="56" height="14" fill="#2a2a30" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="418" y="37" width="14" height="56" fill="#f2f2e6" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="418" y="107" width="14" height="56" fill="#f2f2e6" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="362" y="163" width="56" height="14" fill="#2a2a30" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="348" y="107" width="14" height="56" fill="#2a2a30" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="348" y="37" width="14" height="56" fill="#2a2a30" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="362" y="93" width="56" height="14" fill="#2a2a30" stroke="currentColor" stroke-opacity="0.25"/>
  <text x="390" y="214" text-anchor="middle" fill="currentColor">1 = "bc"</text>
  <rect x="492" y="23" width="56" height="14" fill="#f2f2e6" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="548" y="37" width="14" height="56" fill="#f2f2e6" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="548" y="107" width="14" height="56" fill="#f2f2e6" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="492" y="163" width="56" height="14" fill="#f2f2e6" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="478" y="107" width="14" height="56" fill="#f2f2e6" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="478" y="37" width="14" height="56" fill="#f2f2e6" stroke="currentColor" stroke-opacity="0.25"/>
  <rect x="492" y="93" width="56" height="14" fill="#f2f2e6" stroke="currentColor" stroke-opacity="0.25"/>
  <text x="520" y="214" text-anchor="middle" fill="currentColor">8 = all seven</text>
  <text x="600" y="40" fill="currentColor" font-size="11">each digit: 1 m wide, 2 m tall</text>
  <text x="600" y="58" fill="currentColor" font-size="11">segments: 0.8 x 0.2 m cubes</text>
  <text x="600" y="76" fill="currentColor" font-size="11">digits 1.5 m apart</text>
  <text x="600" y="94" fill="currentColor" font-size="11">unlit: dark gray, not hidden</text>
</svg>
@endhtmlonly

@snippet tetris/assets/scripts/game.lua digits

`makeDisplay` builds a row of digits, seven cubes each, centered on the anchor,
and remembers which cube is which segment. `show` writes a number into them
from the right: the last digit of the value picks a glyph, a string of the
segment letters to light, and integer division by ten moves on to the next
digit. Leading zeros stay dark, except the last digit, so zero reads as "0".
Unlit segments are a dark gray rather than hidden, which is what makes it read
as a display and not a scattering of bars.

Three displays use three colors, since there's no room for labels: white for
the score (six digits), orange for the level (two) and blue for the rows
cleared (three).

## The next piece

@snippet tetris/assets/scripts/game.lua preview

Every piece is four cells, so the preview is four cubes under `Next`. The
board says which piece is next (`next_piece`), and two reflected methods give
its spawn cells and its color, so the shapes and colors live in one place,
the board. `showNext` finds the middle of the piece's bounding box and centers
the four cubes on the anchor. That keeps both the long I and the square O in
the middle of the box.

`pieceCells` returns a `std::vector<glm::vec2>` in C++, and Lua gets an array
of `vec2`. That's the conversion for any reflected method: numbers, strings,
vectors, colors and node handles come across as you'd expect, and arrays of
them become Lua arrays.

## The flow of a game

@snippet tetris/assets/scripts/game.lua flow

`tick` reads `next_piece` every frame and redraws the preview when it changes.
Polling is fine here: it's one integer, and comparing it costs less than any
signal would. It's also safe to read from a tick, because the board only writes
it in `fixedTick`, which never overlaps the tick waves.

`newGame` resets the counters and sets the board's gravity for the starting
level. A game starts by itself when the board's `begin` runs, so `begin` only
needs `newGame` to set up its side. After a game over, Enter or R calls the
board's `restart()` (queued for the next step, like every other request) and
`newGame` again.

## Counting points

@snippet tetris/assets/scripts/game.lua signals

These three run inside the board's fixed step, with every `tick` already
finished, and no other node here has a `fixedTick`. That's why they can write the
score, recolor 81 cubes and change `self.board.gravity` without a thought for
threads. Nothing else runs at the same time.

`onLocked` comes first, for every piece. If the piece completed rows,
`onLines` follows in the same step. When the line count crosses a multiple of
ten, the level goes up, the board gets its new gravity right away (the next
piece already falls faster), and `print` puts a line in the log:

```
Level 2: 1.3 rows a second
Level 3: 1.6 rows a second
Game over: 14320 points, 27 lines, level 3. Enter to play again
```

## Try it

Press **F5**. The score, level and line count start at 0, 1 and 0, and the
preview shows what's coming. Hard drop a few pieces and the score ticks up by
two a row; clear a row and it jumps by 100. After ten rows the level goes up
and you can feel the pieces speed up.

@image html tutorial_tetris_rules_play.svg "Mid-game, a T piece falling: the next box holding a J (1), score 1068 (2), level 1 (3), 4 lines (4), and the game card on the well root showing the same numbers (5)"

To get to the fast levels without playing for ten minutes, stop, select
`Tetris`, set **Start Level** to 12, and play again. Then lose on purpose: the
stack turns gray, the log says "Game over", and Enter starts a new game.

If the digits don't appear, the log will say which anchor is missing ("no node
called Score"); if nothing happens at all, it says "no Board set" and you need
to drag `Board` onto the script's **Board** slot.

Next: @ref tutorial_tetris_polish

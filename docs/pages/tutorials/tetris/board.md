@page tutorial_tetris_board 2. The well and the board

@tableofcontents

The well is a box 10 cells wide and 20 tall. Everything in the game happens
inside it, so we build it first: a few cubes for its walls, then the `Board` node. It owns the grid and draws it.
Once it's in, the board plays by itself: pieces appear and drop until the
pile in the middle reaches the top. You can't steer them yet. That's the next page.

## Where everything goes

Toast Engine is Z-up with +Y forward, and an unrotated camera looks along +Y. Put the
camera on the -Y side and the screen shows the X-Z plane: X runs left to right,
Z bottom to top. One cell is one meter.

```
   Z (up)
   ^
 10 +--+----------------------------+--+
    |  |  row 19                    |  |       Next      (8, 7.5)
    |  |                            |  |
    |  |        Board at            |  |       Score     (8, 2)
  0 +  |        (-3, 0, 0)          |  |
    |  |                            |  |       Level     (8, -3)
    |  |  row 0                     |  |
-10 +  +----------------------------+  |       Lines     (8, -7.5)
    +--+---------- Floor -----------+--+
      -8.5  -8                      2  2.5                --> X
     Left Wall   column 0 ... 9    Right Wall

   Camera at (2, -30, 0), looking along +Y, into the page
```

The board sits at x = -3, so its ten columns span -8 to 2 and its twenty rows
-10 to 10. The right-hand side holds the next piece and three numbers; page 5
builds those. The camera is centered between the two at x = 2.

At 30 m with a 45 degree vertical field of view (the camera's default is 70;
we set 45 below), it sees about 12.4 m above and below its center (30 x tan 22.5°).
The well is 21 m tall with its floor, from z = -11 to 10. That leaves about
two meters of margin above it and a bit over one below. @ref tutorial_pong_court
explains the field-of-view sum in more detail if you want it.

## The static parts of the scene

1. In the asset browser, right-click `assets` and pick **Node 3D**. Name the
   file `well`, and double-click it to open it.
2. Rename the root to `Tetris`. Leave it at the origin with no rotation.
3. Add these children to `Tetris` with **Add** in the Hierarchy header:

| Name | Type | Position | Scale | Other |
|---|---|---|---|---|
| Camera | Camera | 2, -30, 0 | 1, 1, 1 | **fov** 45 |
| Well | Cube | -3, 0.6, 0 | 10, 0.1, 20 | **color** 0.07, 0.07, 0.09 |
| Left Wall | Cube | -8.5, 0, 0 | 1, 1, 20 | **color** 0.45, 0.46, 0.52 |
| Right Wall | Cube | 2.5, 0, 0 | 1, 1, 20 | **color** 0.45, 0.46, 0.52 |
| Floor | Cube | -3, 0, -10.5 | 12, 1, 1 | **color** 0.45, 0.46, 0.52 |

`Well` is a thin dark slab 0.6 m behind the cells (+Y is away from the
camera). It's the background of the playing area, and in the editor it's also
the only thing that shows where the board will draw, because the board makes
its cubes when the game starts.

4. Save, then set it as the start scene: **Project Settings** (**Ctrl+,**),
   **Game** page, drag `well.tnode` onto **Start scene**. The editor writes
   `config/gameplay.toml`:

@include tetris/config/gameplay.toml

@image html tutorial_tetris_well_editor.svg "well.tnode in the editor: the children in the Hierarchy (1), the empty well between its walls (2), and the dark Next Box panel off to the right (3)"

## Why the board is C++

The pieces and the score could all be Lua; nothing here needs to be fast. We
put the board in C++ for two other reasons. It's nearly all array work (copy
this row there, check these four cells, shuffle seven numbers), which reads
plainly in C++ and has no engine API in it to speak of. And it's the one object
everybody else talks to, so it should have a fixed interface: reflected
methods the scripts call, reflected fields the Inspector shows, and signals
that say what happened. Lua keeps the parts you'll change while you play: the
controls, the score and the speed.

The board is about 800 lines with its header, a good part of it comments.
Typing it in from these pages would be a poor use of your evening, so copy the
two files from the example now:

- `docs/examples/tetris/lib/src/tetris/board.hpp` to `lib/src/tetris/board.hpp`
- `docs/examples/tetris/lib/src/tetris/board.cpp` to `lib/src/tetris/board.cpp`

Then press **F7** (**Build > Recompile extensions**). The rest of this page,
and the next two, read the files a part at a time.

## The class

@snippet tetris/lib/src/tetris/board.hpp class

`[[ToastNode]]` registers it as `tetris::Board`, with a purple grid icon in the
Hierarchy. `Game` shows it in italics in the Add menu so your game's own types
stand out from the extensions'. `TETRIS_API` is the export macro the build makes
from the manifest's namespace. The lifecycle functions, `begin` and
`fixedTick`, are found by name; they don't need `virtual`, `override` or any
registration. @ref manual_reflection lists every attribute.

The reflected fields, the ones you'll see in the Inspector:

| Field | What it does | Used on |
|---|---|---|
| `gravity` | Rows per second a piece falls on its own. The rules script raises it every level | page 4, page 5 |
| `lock_delay` | Seconds a piece may rest on the stack before it locks | page 4 |
| `max_lock_resets` | How often moving a resting piece restarts that timer | page 4 |
| `clear_delay` | Seconds full rows flash before they go | page 4 |
| `ghost` | Draws where a hard drop would land | page 6 |
| `seed` | Fixes the piece order; 0 shuffles differently each game | page 3 |
| `cell_type` | Node type of the 200 cell cubes, by name | this page |
| `cell_size` | Size of a cell cube; under 1 leaves a gap | this page |
| `phase` | What the board is doing. `ReadOnly`: shown grayed out, never saved | page 4 |
| `next_piece` | The piece after the falling one, 0 to 6. Also `ReadOnly` | page 5 |

`phase` is an `enum class`, which reflection stores as an integer. `Enum(...)`
gives it readable names in the Inspector. From Lua it reads as a number.

## The grid is 200 bytes

The whole state of the well is one array:

```cpp
std::array<u8, k_columns * k_rows> m_well {};    // 0 is empty, otherwise piece kind + 1
```

A cell holds 0 when it's empty and the kind of the piece that filled it, plus
one, when it's not. The kind is only there for the color; the rules only ever
ask "empty or not". It's row-major from the floor, so cell (column, row) is
`m_well[row * 10 + column]`:

@htmlonly
<svg width="560" height="230" viewBox="0 0 560 230" xmlns="http://www.w3.org/2000/svg" font-family="Helvetica, Arial, sans-serif" font-size="11">
  <g fill="none" stroke="currentColor" stroke-opacity="0.5">
    <rect x="40" y="20" width="400" height="40"/>
    <rect x="40" y="110" width="400" height="40"/>
    <rect x="40" y="150" width="400" height="40"/>
  </g>
  <g stroke="currentColor" stroke-opacity="0.3">
    <line x1="80" y1="20" x2="80" y2="60"/><line x1="120" y1="20" x2="120" y2="60"/><line x1="160" y1="20" x2="160" y2="60"/><line x1="200" y1="20" x2="200" y2="60"/><line x1="240" y1="20" x2="240" y2="60"/><line x1="280" y1="20" x2="280" y2="60"/><line x1="320" y1="20" x2="320" y2="60"/><line x1="360" y1="20" x2="360" y2="60"/><line x1="400" y1="20" x2="400" y2="60"/>
    <line x1="80" y1="110" x2="80" y2="190"/><line x1="120" y1="110" x2="120" y2="190"/><line x1="160" y1="110" x2="160" y2="190"/><line x1="200" y1="110" x2="200" y2="190"/><line x1="240" y1="110" x2="240" y2="190"/><line x1="280" y1="110" x2="280" y2="190"/><line x1="320" y1="110" x2="320" y2="190"/><line x1="360" y1="110" x2="360" y2="190"/><line x1="400" y1="110" x2="400" y2="190"/>
  </g>
  <g fill="currentColor" text-anchor="middle">
    <text x="60" y="44">190</text><text x="100" y="44">191</text><text x="140" y="44">192</text><text x="420" y="44">199</text>
    <text x="60" y="134">10</text><text x="100" y="134">11</text><text x="140" y="134">12</text><text x="420" y="134">19</text>
    <text x="60" y="174">0</text><text x="100" y="174">1</text><text x="140" y="174">2</text><text x="180" y="174">3</text><text x="420" y="174">9</text>
    <text x="240" y="90">...</text>
  </g>
  <rect x="160" y="110" width="40" height="40" fill="#E5322D" fill-opacity="0.35" stroke="#E5322D"/>
  <text x="180" y="134" fill="#E5322D" text-anchor="middle">13</text>
  <g fill="currentColor" font-size="11">
    <text x="0" y="44">row 19</text><text x="0" y="134">row 1</text><text x="0" y="174">row 0</text>
    <text x="40" y="208">column 0</text><text x="400" y="208">column 9</text>
  </g>
  <text x="456" y="128" fill="#E5322D">(3, 1)</text>
  <text x="456" y="144" fill="#E5322D">= 1 x 10 + 3</text>
  <text x="456" y="160" fill="#E5322D">= 13</text>
</svg>
@endhtmlonly

Row 0 at the bottom matches the screen, where Z goes up, so "down" is always
`row - 1` and nobody has to flip anything in their head. The falling piece
isn't in the array. It's a separate `Piece` (kind, rotation, column, row) that
only gets written into `m_well` when it locks. That keeps every "does it fit?"
question simple: the array is everything that's settled, and the piece is the
one thing that isn't.

## Drawing with a pool of cubes

The obvious way to draw a block game is to create a cube when a piece locks and
destroy cubes when their row clears. Don't. It means creating and destroying nodes several times a second from the middle
of a fixed step. It also means keeping a second structure in sync with
`m_well` that says which node is which cell.

The board does the opposite. It creates one cube per cell when the game starts (200 in all) and never
again. After that, drawing is a matter of setting
each cube to match its cell: hidden if the cell is empty, the piece's color if
it isn't.

| | A node per block | A cube per cell (what we do) |
|---|---|---|
| Nodes created during play | Every lock, 4 at a time | None; 200 at the start |
| Line clear | Destroy 10 per row, move every node above | Change some colors |
| Keeping it in sync with the grid | A map from cell to node, updated everywhere | The cube for cell i is `m_cells[i]` |
| Cost of a frame where nothing moves | Nothing | Nothing (see below) |

### Making the pool

@snippet tetris/lib/src/tetris/board.cpp begin

The `playMode()` check comes first, for a reason worth remembering. The editor
runs `begin` on the scene you're editing as well as the one you play. A cube
created there would be a real child of the board in your scene, and the next
**Ctrl+S** would save all 200 of them into `well.tnode`. So in the editor the
board does nothing at all, and only the play copy that F5 makes (or the
player) gets a pool.

`create(cell_type)` makes a child of any reflected node type given its full
name. It runs the child's `init` and `begin` before it returns. The name is a field rather
than `"edr::Cube"` written into the code, so the board doesn't depend on our
renderer: any 3D node type with a `color` field works. If the name is wrong,
`create` falls back to a plain `toast::Node`, `.as<toast::Node3D>()` gives an empty box. The board then says so in the log
and stays off.

Each cube gets a name for the Hierarchy ("Cell 3 1") and a position relative to
the board, which is its parent. Column 0 is 4.5 m left of the board's origin
and row 0 is 9.5 m below it, so the 10 x 20 cells are centered on the board.
Move the `Board` node and the whole well moves with it.

\note `create()` on a node in a running tree is safe from any thread; it takes
the tree's write lock. We call it from `begin`, which the engine runs on the
main thread for C++ nodes, before the first tick. A Lua script that creates
nodes from `tick` should wrap the call in `defer()`, as @ref scripting_globals_defer
explains.

### Painting only what changed

@snippet tetris/lib/src/tetris/board.cpp paint

`paint()` runs at the end of every fixed step. It works in two passes.

The first pass builds `want`, what every cell should show, as one 16-bit code
per cell: what kind of look (empty, solid, ghost, flashing, dead) in the high
byte, and the piece kind in the low byte. Settled cells come from `m_well`.
Then the parts that aren't in `m_well` go on top: rows that are flashing before
they clear, the ghost, and the falling piece. Pages 4 and 6 come back to the
flash and the ghost.

The second pass compares `want` with `m_painted`, the code each cube was last
set to, and only touches the cubes that differ. On a typical step that's the
four cells the piece left and the four it moved into. On a step where nothing
moved, it's none, and `paint()` costs 200 integer comparisons.

That matters more than it looks, because setting a cube isn't free:

- `cube.set("color", ...)` looks the field up by name through reflection, so
  the board needs no header from the renderer. It also calls the cube's
  `onReflectedFieldChanged()`, the same as an Inspector edit would.
- `cube.enabled(false)` hides an empty cell. Disabled nodes aren't drawn, and
  the call tells the node's owner and runs `onDisable` on the spot.

Doing either for all 200 cubes, 60 times a second, would work. Doing it for
eight is better, and it's no harder to write.

\hood
`paint()` writes to other nodes, so where it runs matters. It's called from
`fixedTick`, which starts after every node's `tick` has finished. Fixed ticks run
in parallel with each other, but the board is the only node in this game that has
one, so nothing else is touching the cubes: the renderer reads them later, in its
extension `tick`. If you give another node a `fixedTick` that looks at the
cubes, make it depend on the board. @ref manual_ticking has the full order of a frame.
\endhood

## Put the board in the scene

1. With `Tetris` selected, **Add** a **Board**. It's the one in italics.
2. Set its position to -3, 0, 0.
3. Save.

@image html tutorial_tetris_board_inspector.svg "The Board's cards in the Inspector, with Phase and Next Piece grayed out"

In the file, the board is one short chunk. Every other field keeps its
default because it isn't written:

```
[Board type=tetris::Board]
m_uid @uid = TetrisBrd00
m_parent @uid = TetrisRoot0
m_local_enabled @bool = true
position @vec3 = -3 0 0
```

We wrote the example's scene by hand, which is why its uids are readable. If
you do the same, there's one catch. A uid is a 64-bit number written as 11
base64 characters, and 11 characters hold 66 bits, so the last one only keeps
four of its six. It has to be one of `A E I M Q U Y c g k o s w 0 4 8`, or the
uid reads back as a slightly different string: `TetrisBoard` comes back as
`TetrisBoarc`. Everything still loads, but the editor saves the changed
spelling, and a search for the one you wrote finds nothing. That's why the
board's is `TetrisBrd00`.

## Try it

Press **F5**. The board fills itself with cubes, takes a piece from the bag,
and drops it at one row a second. It lands in the middle, waits half a second,
locks, and the next one appears. Nobody's steering, so they pile up in the
middle until one can't spawn and the game is over: the stack turns gray.

@image html tutorial_tetris_board_play.svg "Game over. Board's Cell children in the Hierarchy, the ones that are empty marked disabled (1), the stack gone gray (2), and Phase set to Over (3). The score displays come from a later chapter"

While it plays, select `Board` and watch **Phase** change from Falling to
Locking and back. Expand `Board` in the Hierarchy and you'll find the 200
cells, named by column and row. Stop, set **Cell Size** to 0.6, and play again:
the gaps between cells are now obvious, which is a good way to see that each
cell really is its own cube.

Next: @ref tutorial_tetris_pieces

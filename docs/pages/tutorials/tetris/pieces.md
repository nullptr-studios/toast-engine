@page tutorial_tetris_pieces 3. Pieces, the bag and rotation

@tableofcontents

So far the board plays alone. This page goes through how it describes the seven pieces and picks which
comes next, then how it moves and turns one without letting it into a wall. Then we give it a keyboard: a short script on the board that
turns held keys into the board's own `move` and `rotate` calls.

## Seven pieces, each in a box

Every piece is four cells. The board stores each kind as those four cells at
spawn, counted from the bottom-left of a small square box, plus the size of the
box:

@snippet tetris/lib/src/tetris/board.cpp shapes

@htmlonly
<svg width="542" height="122" viewBox="0 0 542 122" xmlns="http://www.w3.org/2000/svg" font-family="Helvetica, Arial, sans-serif" font-size="12">
  <rect x="10" y="10" width="72" height="72" fill="none" stroke="currentColor" stroke-opacity="0.5"/>
  <line x1="28" y1="10" x2="28" y2="82" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="10" y1="28" x2="82" y2="28" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="46" y1="10" x2="46" y2="82" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="10" y1="46" x2="82" y2="46" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="64" y1="10" x2="64" y2="82" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="10" y1="64" x2="82" y2="64" stroke="currentColor" stroke-opacity="0.2"/>
  <rect x="11" y="29" width="16" height="16" fill="#4dd9f2"/>
  <rect x="29" y="29" width="16" height="16" fill="#4dd9f2"/>
  <rect x="47" y="29" width="16" height="16" fill="#4dd9f2"/>
  <rect x="65" y="29" width="16" height="16" fill="#4dd9f2"/>
  <text x="46.0" y="98" text-anchor="middle" fill="currentColor">0 I</text>
  <text x="46.0" y="112" text-anchor="middle" fill="currentColor" font-size="10">box 4</text>
  <rect x="104" y="46" width="36" height="36" fill="none" stroke="currentColor" stroke-opacity="0.5"/>
  <line x1="122" y1="46" x2="122" y2="82" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="104" y1="64" x2="140" y2="64" stroke="currentColor" stroke-opacity="0.2"/>
  <rect x="105" y="65" width="16" height="16" fill="#f2d94d"/>
  <rect x="123" y="65" width="16" height="16" fill="#f2d94d"/>
  <rect x="105" y="47" width="16" height="16" fill="#f2d94d"/>
  <rect x="123" y="47" width="16" height="16" fill="#f2d94d"/>
  <text x="122.0" y="98" text-anchor="middle" fill="currentColor">1 O</text>
  <text x="122.0" y="112" text-anchor="middle" fill="currentColor" font-size="10">box 2</text>
  <rect x="162" y="28" width="54" height="54" fill="none" stroke="currentColor" stroke-opacity="0.5"/>
  <line x1="180" y1="28" x2="180" y2="82" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="162" y1="46" x2="216" y2="46" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="198" y1="28" x2="198" y2="82" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="162" y1="64" x2="216" y2="64" stroke="currentColor" stroke-opacity="0.2"/>
  <rect x="163" y="47" width="16" height="16" fill="#b366e6"/>
  <rect x="181" y="47" width="16" height="16" fill="#b366e6"/>
  <rect x="199" y="47" width="16" height="16" fill="#b366e6"/>
  <rect x="181" y="29" width="16" height="16" fill="#b366e6"/>
  <text x="189.0" y="98" text-anchor="middle" fill="currentColor">2 T</text>
  <text x="189.0" y="112" text-anchor="middle" fill="currentColor" font-size="10">box 3</text>
  <rect x="238" y="28" width="54" height="54" fill="none" stroke="currentColor" stroke-opacity="0.5"/>
  <line x1="256" y1="28" x2="256" y2="82" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="238" y1="46" x2="292" y2="46" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="274" y1="28" x2="274" y2="82" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="238" y1="64" x2="292" y2="64" stroke="currentColor" stroke-opacity="0.2"/>
  <rect x="239" y="47" width="16" height="16" fill="#73d966"/>
  <rect x="257" y="47" width="16" height="16" fill="#73d966"/>
  <rect x="257" y="29" width="16" height="16" fill="#73d966"/>
  <rect x="275" y="29" width="16" height="16" fill="#73d966"/>
  <text x="265.0" y="98" text-anchor="middle" fill="currentColor">3 S</text>
  <text x="265.0" y="112" text-anchor="middle" fill="currentColor" font-size="10">box 3</text>
  <rect x="314" y="28" width="54" height="54" fill="none" stroke="currentColor" stroke-opacity="0.5"/>
  <line x1="332" y1="28" x2="332" y2="82" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="314" y1="46" x2="368" y2="46" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="350" y1="28" x2="350" y2="82" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="314" y1="64" x2="368" y2="64" stroke="currentColor" stroke-opacity="0.2"/>
  <rect x="315" y="29" width="16" height="16" fill="#f25959"/>
  <rect x="333" y="29" width="16" height="16" fill="#f25959"/>
  <rect x="333" y="47" width="16" height="16" fill="#f25959"/>
  <rect x="351" y="47" width="16" height="16" fill="#f25959"/>
  <text x="341.0" y="98" text-anchor="middle" fill="currentColor">4 Z</text>
  <text x="341.0" y="112" text-anchor="middle" fill="currentColor" font-size="10">box 3</text>
  <rect x="390" y="28" width="54" height="54" fill="none" stroke="currentColor" stroke-opacity="0.5"/>
  <line x1="408" y1="28" x2="408" y2="82" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="390" y1="46" x2="444" y2="46" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="426" y1="28" x2="426" y2="82" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="390" y1="64" x2="444" y2="64" stroke="currentColor" stroke-opacity="0.2"/>
  <rect x="391" y="29" width="16" height="16" fill="#4d80f2"/>
  <rect x="391" y="47" width="16" height="16" fill="#4d80f2"/>
  <rect x="409" y="47" width="16" height="16" fill="#4d80f2"/>
  <rect x="427" y="47" width="16" height="16" fill="#4d80f2"/>
  <text x="417.0" y="98" text-anchor="middle" fill="currentColor">5 J</text>
  <text x="417.0" y="112" text-anchor="middle" fill="currentColor" font-size="10">box 3</text>
  <rect x="466" y="28" width="54" height="54" fill="none" stroke="currentColor" stroke-opacity="0.5"/>
  <line x1="484" y1="28" x2="484" y2="82" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="466" y1="46" x2="520" y2="46" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="502" y1="28" x2="502" y2="82" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="466" y1="64" x2="520" y2="64" stroke="currentColor" stroke-opacity="0.2"/>
  <rect x="503" y="29" width="16" height="16" fill="#fa9940"/>
  <rect x="467" y="47" width="16" height="16" fill="#fa9940"/>
  <rect x="485" y="47" width="16" height="16" fill="#fa9940"/>
  <rect x="503" y="47" width="16" height="16" fill="#fa9940"/>
  <text x="493.0" y="98" text-anchor="middle" fill="currentColor">6 L</text>
  <text x="493.0" y="112" text-anchor="middle" fill="currentColor" font-size="10">box 3</text>
</svg>
@endhtmlonly

The numbers under each piece are its kind, the index into this table. Lua sees
the same numbers in `next_piece` on page 5. The colors are the ones most
falling-block games use, which players read without thinking: the long one is
cyan, the square yellow.

The box isn't decoration. It's what the piece turns inside, and its size is why
the I and O behave differently from the other five.

## Turning a piece

The board never stores turned shapes. A `Piece` is a kind, a rotation from 0 to
3 (quarter turns clockwise from spawn), and the column and row of its box's
bottom-left corner. Whenever the board needs the four cells in the well, it
turns the spawn cells on the spot:

@snippet tetris/lib/src/tetris/board.cpp cells

One quarter turn clockwise inside an n x n box, with y going up, sends a cell
at (x, y) to (y, n - 1 - x). Here's the T going round, with its top cell
marked so you can follow it:

@htmlonly
<svg width="396" height="94" viewBox="0 0 396 94" xmlns="http://www.w3.org/2000/svg" font-family="Helvetica, Arial, sans-serif" font-size="12">
  <rect x="10" y="10" width="54" height="54" fill="none" stroke="currentColor" stroke-opacity="0.5"/>
  <line x1="28" y1="10" x2="28" y2="64" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="10" y1="28" x2="64" y2="28" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="46" y1="10" x2="46" y2="64" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="10" y1="46" x2="64" y2="46" stroke="currentColor" stroke-opacity="0.2"/>
  <rect x="11" y="29" width="16" height="16" fill="#b366e6"/>
  <rect x="29" y="29" width="16" height="16" fill="#b366e6"/>
  <rect x="47" y="29" width="16" height="16" fill="#b366e6"/>
  <rect x="29" y="11" width="16" height="16" fill="#b366e6"/>
  <circle cx="37.0" cy="19.0" r="4" fill="#1e1e1e"/>
  <text x="37.0" y="80" text-anchor="middle" fill="currentColor">rotation 0</text>
  <text x="76" y="41.0" fill="#E5322D" font-size="16">&#8594;</text>
  <rect x="104" y="10" width="54" height="54" fill="none" stroke="currentColor" stroke-opacity="0.5"/>
  <line x1="122" y1="10" x2="122" y2="64" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="104" y1="28" x2="158" y2="28" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="140" y1="10" x2="140" y2="64" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="104" y1="46" x2="158" y2="46" stroke="currentColor" stroke-opacity="0.2"/>
  <rect x="123" y="11" width="16" height="16" fill="#b366e6"/>
  <rect x="123" y="29" width="16" height="16" fill="#b366e6"/>
  <rect x="123" y="47" width="16" height="16" fill="#b366e6"/>
  <rect x="141" y="29" width="16" height="16" fill="#b366e6"/>
  <circle cx="149.0" cy="37.0" r="4" fill="#1e1e1e"/>
  <text x="131.0" y="80" text-anchor="middle" fill="currentColor">rotation 1</text>
  <text x="170" y="41.0" fill="#E5322D" font-size="16">&#8594;</text>
  <rect x="198" y="10" width="54" height="54" fill="none" stroke="currentColor" stroke-opacity="0.5"/>
  <line x1="216" y1="10" x2="216" y2="64" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="198" y1="28" x2="252" y2="28" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="234" y1="10" x2="234" y2="64" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="198" y1="46" x2="252" y2="46" stroke="currentColor" stroke-opacity="0.2"/>
  <rect x="235" y="29" width="16" height="16" fill="#b366e6"/>
  <rect x="217" y="29" width="16" height="16" fill="#b366e6"/>
  <rect x="199" y="29" width="16" height="16" fill="#b366e6"/>
  <rect x="217" y="47" width="16" height="16" fill="#b366e6"/>
  <circle cx="225.0" cy="55.0" r="4" fill="#1e1e1e"/>
  <text x="225.0" y="80" text-anchor="middle" fill="currentColor">rotation 2</text>
  <text x="264" y="41.0" fill="#E5322D" font-size="16">&#8594;</text>
  <rect x="292" y="10" width="54" height="54" fill="none" stroke="currentColor" stroke-opacity="0.5"/>
  <line x1="310" y1="10" x2="310" y2="64" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="292" y1="28" x2="346" y2="28" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="328" y1="10" x2="328" y2="64" stroke="currentColor" stroke-opacity="0.2"/>
  <line x1="292" y1="46" x2="346" y2="46" stroke="currentColor" stroke-opacity="0.2"/>
  <rect x="311" y="47" width="16" height="16" fill="#b366e6"/>
  <rect x="311" y="29" width="16" height="16" fill="#b366e6"/>
  <rect x="311" y="11" width="16" height="16" fill="#b366e6"/>
  <rect x="293" y="29" width="16" height="16" fill="#b366e6"/>
  <circle cx="301.0" cy="37.0" r="4" fill="#1e1e1e"/>
  <text x="319.0" y="80" text-anchor="middle" fill="currentColor">rotation 3</text>
</svg>
@endhtmlonly

The box is what keeps a piece from wandering as it turns. Each turn is a
rotation about the box's center, so the T spins in place instead of drifting
off to one side. The O's 2 x 2 box maps the square onto itself, so turning it
changes nothing. The I's box is 4 x 4, and its center falls between cells,
which is why an I swaps between the second and third column (or row) of its box
as it turns. That's exactly how the commercial games turn their pieces too, if
you've ever wondered why the I seems to wobble.

`fits()` is the other half. A piece fits if none of its cells is through a
wall or the floor and none lands on a filled cell. Cells above the top of the
well count as open air. That lets you turn a piece that's just spawned and
pokes over the top, and page 4 deals with a piece that locks up there.

## Which piece is next: the bag

Pick each piece uniformly at random and you'll get runs that feel unfair:
three S pieces in a row, or no I for forty pieces. Both happen. A run of 30
without an I has roughly a 1 % chance on any given stretch, and a player meets
one every few games.

Modern falling-block games use a *bag* instead, and so do we:

@snippet tetris/lib/src/tetris/board.cpp bag

Put one of each kind in a bag and shuffle it. Deal the seven in order. When
the bag is empty, fill it again and shuffle:

```
bag 1:  I  T  L  O  Z  J  S  |  bag 2:  O  S  J  T  Z  L  I  |  bag 3:  ...
        ^                                                 ^
        the worst case for an I: first in one bag, last in the next, 12 pieces between
```

Every seven pieces contain each kind exactly once. The longest you can wait for
a particular piece is twelve (it was first in one bag and last in the next),
and you never get more than two of the same in a row.

| | Uniform random | 7-bag |
|---|---|---|
| Longest wait for an I | No limit | 12 pieces |
| Same piece three times running | About 1 in 49 at any point | Never |
| Predictable | No | A little: the last piece of a bag is whatever hasn't come yet |

The shuffle is Fisher-Yates. Walk the array from the back; for each slot, swap
it with a random slot at or before it. It's five lines and it makes every one
of the 5040 orders equally likely. The tempting shortcut (swap each slot with *any* random slot) looks the same
and isn't: some orders come up more
often than others.

The generator is a `std::mt19937` member, seeded in `startGame`:

@snippet tetris/lib/src/tetris/board.cpp start

With `seed` at 0, every game gets a fresh seed from `std::random_device`. Set
it to any other number and the piece order is the same every game, which is
what you want while you're testing a change to the rules.

## Spawning

@snippet tetris/lib/src/tetris/board.cpp spawn

The new piece is the old `next_piece`, and a fresh one is dealt into
`next_piece` right away, so the preview always has something to show. It
spawns in rotation 0, centered, with its highest cell on the top row:

| Box size | Pieces | Column of the box | Columns the piece covers |
|---|---|---|---|
| 2 | O | 4 | 4 and 5 |
| 3 | T S Z J L | 3 | 3 to 5 (left of center: there's no middle column in ten) |
| 4 | I | 3 | 3 to 6 |

If the piece doesn't fit where it spawns, the stack has reached the top. Game
over. Page 4 covers that, along with the timers `spawn` resets.

## Moving and turning, with kicks

A move is "try it and keep it if it fits":

@snippet tetris/lib/src/tetris/board.cpp move

The bits about `m_lowest_row` and `onMovedWhileResting()` are for the lock
delay on the next page. Ignore them for now.

Turning is a move too, but with a twist. A T standing upright against the left
wall can't turn clockwise in place, because the turned piece would stick one
column into the wall. Refusing the turn is correct and feels terrible: the
player pressed the key and nothing happened. So the board doesn't give up when a turned piece doesn't fit. It tries the
piece again nudged a little and keeps the first position that works. Those nudges are called *kicks*:

@snippet tetris/lib/src/tetris/board.cpp kicks

@snippet tetris/lib/src/tetris/board.cpp rotate

Here's that T against the wall. Columns are counted from the wall, and `#` is
the piece:

```
 rotation 1               rotation 2, in place           rotation 2, kick (+1, 0)
 |#                       |                              |
 |##        turn cw      #|##     doesn't fit:           |###
 |#        -------->      |#      column -1 is wall      | #
 |                        |       kick (0, 0) fails,     |
 |0123                   -|0123   kick (-1, 0) fails     |0123
```

The order of the kicks is the board's preference: stay put, then one column
left, then one right, then one row up (a *floor kick*, for turning a piece
that's lying on the stack), and for the I only, two columns either way.

These are deliberately simple. The commercial games use the Super Rotation
System, which has a separate table of five kicks for each piece, each starting
rotation and each direction. That's what makes advanced tricks like T-spins
possible. Our four kicks are enough for a game that feels fair, and the
table is the place to start if you want the real thing; page 6 says a little
more.

## Requests from scripts

The scripts call `move`, `rotate`, `softDrop`, `hardDrop` and `restart` from
their `tick`. Those run on worker threads, at the same time as other nodes
tick. The board's data, on the other hand, belongs to `fixedTick`, which runs
later, on the main thread, when no tick is running. So the five public methods
don't touch the well. They write the request down:

@snippet tetris/lib/src/tetris/board.cpp commands_impl

and the next fixed step carries them out in the order they came in:

@snippet tetris/lib/src/tetris/board.cpp run_commands

@htmlonly
<pre class="mermaid">
sequenceDiagram
  participant C as controls.lua (worker thread)
  participant Q as m_commands (mutex)
  participant B as Board::fixedTick (after every tick)
  Note over C: tick wave
  C->>Q: self:move(-1) -> push(left)
  C->>Q: self:rotate(1) -> push(rotate_cw)
  Note over B: fixed step
  B->>Q: swap the list out under the lock
  B->>B: tryMove(-1, 0), tryRotate(1)
  B->>B: gravity, lock timer, paint()
</pre>
@endhtmlonly

The mutex is cheap insurance. Only one script calls the board in this game,
so two pushes never happen at once, but if you add a second (a computer player,
say, or a replay), the board stays correct without anyone thinking about it.
`runCommands` holds the lock just long enough to swap the list out, and works
on its own copy.

A request that comes in when there's no piece to move, while rows are flashing
or after the game is over, is dropped. And a hard drop ends the batch: anything
queued after it in the same step was meant for the piece that just locked, not
for the one that replaces it.

The price of queueing is a little latency. A key pressed in this frame's tick
takes effect at the next fixed step, which is at most 1/60 s away. Nobody can
feel that, and in exchange the board never has to think about threads anywhere
else.

## The controls script

Create `assets/scripts/controls.lua` and attach it to **Board** (not to the
root): select `Board`, and add the script to the **Scripts** list on its Node
card. A script on a C++ node is the same node from Lua's point of view, so
`self:move(-1)` calls the board's reflected `move` directly.

The keys:

@snippet tetris/assets/scripts/controls.lua controls

| Action | Keys | Does |
|---|---|---|
| `piece_left`, `piece_right` | Left, Right, A, D | Shift one column, then repeat while held |
| `piece_down` | Down, S | Soft drop: fall faster while held |
| `rotate_cw` | Up, X, W | Turn clockwise |
| `rotate_ccw` | Z, Q | Turn counterclockwise |
| `hard_drop` | Space | Drop to the bottom and lock at once |

An action can have any number of keys, so `bindControls` unbinds each action
once and then binds every key in its list. Unbinding first matters because
Mini Input lives as long as the editor does, and without it each F5 would add
another copy of every key. `begin` binds only in a running game; in the editor
it just sets up the script's own state:

@snippet tetris/assets/scripts/controls.lua begin

\warning A call to a reflected method also runs any script function with the
same name on that node (@ref manual_reflection calls it "a call runs the whole
chain"). If this script had its own function called `move`, `self:move(-1)`
would call the C++ method and then the Lua one. That's why the script has
nothing named `move`, `rotate`, `softDrop`, `hardDrop` or `restart`.

### Holding a key down

@snippet tetris/assets/scripts/controls.lua vars

@snippet tetris/assets/scripts/controls.lua tick

Turns and hard drops are one per press: `minput.pressed` is true on the one
frame a key goes down. Sideways movement is different. Tap and the piece moves
one column; hold and it should slide across the well, but not instantly,
otherwise a tap moves it two or three columns. Every game in the genre solves
this the same way, with a delay before the repeat starts (often called DAS)
and a shorter interval between repeats after that (ARR):

```
key held     |====================================================|
moves        ^                  ^     ^     ^     ^     ^     ^
time (s)     0                0.17  0.22  0.27  0.32  0.37  0.42
             |<-repeat_delay->|<---->| repeat_interval
```

The script keeps the direction it saw last frame in `self._direction`. A new direction moves at once and starts the delay. Switching from left to
right without letting go counts as new. A held direction counts the timer down and
moves each time it runs out. The `while` loop catches up if a slow frame
skipped more than one repeat.

Soft drop is the same idea without the delay: while the key is held, one row
every `1 / soft_drop_speed` seconds. Each soft-dropped row is worth a point on
page 5, so the board counts them.

All three numbers are script variables with units, so you'll see them on the
script's card in the Inspector and can tune them while you play. They're
yours to argue about. Players who are good at the genre like a short delay and
a very short interval; beginners overshoot with either.

## Try it

Press **F5** and click in the viewport so the game gets the keyboard. Move,
turn and drop pieces. Push a T against the left wall and stand it upright. Now turn it: it kicks
out one column. Tap left once and it moves exactly one
column; hold it and it slides to the wall.

@image html tutorial_tetris_pieces_play.svg "An L piece on its side against the right wall (1), the controls card on Board with its repeat delay, repeat interval and soft drop speed (2), and Phase reading Falling (3)"

To try the kicks without the piece falling away, select `Board` while playing
and set **Gravity** to 0. Now a piece hangs where it spawned until you move
it, and you can push it into corners at your leisure. Hard drop still works.
The change is thrown away when you stop.

Then stop, set **Seed** to 1, and play twice. The pieces come in the same
order both times.

Next: @ref tutorial_tetris_falling

@page tutorial_tetris_falling 4. Gravity, locking and clearing lines

@tableofcontents

Pieces fall, land, lock, and sometimes complete a row. Each of those has a
timer or a rule behind it, and how the numbers are set is most of what makes a
block game feel good or feel cheap. This page is the board's `fixedTick` and
everything it calls.

## The board as a state machine

At any moment the board is in one of five phases, and `phase` in the Inspector
tells you which. Two decisions sit between them, drawn as diamonds: where a new
piece goes, and what happens when one locks.

@htmlonly
<pre class="mermaid">
stateDiagram-v2
  state spawn &lt;&lt;choice&gt;&gt;
  state lock &lt;&lt;choice&gt;&gt;
  [*] --> off
  off --> spawn: begin, in a running game
  spawn --> falling: the piece fits
  spawn --> over: it doesn't<br/>(block out)<br/>game_over
  falling --> locking: resting
  locking --> falling: slid off
  locking --> lock: lock timer ran out
  falling --> lock: hard drop
  locking --> lock: hard drop
  lock --> over: above the well<br/>(lock out)<br/>game_over
  lock --> clearing: rows full<br/>lines_cleared(n)
  lock --> spawn: no full rows
  clearing --> spawn: clear_delay later,<br/>full rows removed
  over --> spawn: restart()
</pre>
@endhtmlonly

`piece_locked` fires on every trip through the lock diamond, before anything
else happens. `off` is where the board sits in the editor, and in a game whose
cell pool couldn't be made.

## One fixed step

@snippet tetris/lib/src/tetris/board.cpp fixed_tick

`fixedTick` runs once per fixed step, 60 times a second by default
(`time.fixed.rate`), however fast the frames come. At 144 FPS most frames run
no step and some run one; at 30 FPS every frame runs two. Everything that
counts time in the board adds `fixedDelta()`, the length of one step, so a
piece takes exactly as long to fall on a fast machine as on a slow one.

\warning Don't use `Time::delta()` in a fixed step. That's the length of the
whole frame, so on a frame with two steps every timer would run twice as fast.
@ref manual_time explains the accumulator behind the steps.

The order inside a step is deliberate. Requests from the scripts go first, so
a move made this frame is in place before gravity checks what's below the
piece. Then the phase does its work. Painting goes last, so what's drawn is
always the result of a complete step.

Pong's ball also moved in fixed steps, and it drew itself between them, by
blending its last two positions in `lateTick`. The board doesn't bother: it
moves in whole cells, and a cell that slid smoothly from one row to the next
would look wrong in this genre. A piece jumps a row at a time, the way it
always has.

## Gravity, a fraction of a row at a time

@snippet tetris/lib/src/tetris/board.cpp gravity

At level 1, `gravity` is one row per second. A step is 1/60 s, so each step
adds 1/60 of a row to `m_fall`, and every sixtieth step the bank reaches one
and the piece drops. Later levels add more per step:

| `gravity` (rows/s) | Added per step | What you see |
|---|---|---|
| 1 | 0.017 | One row a second |
| 15.6 (level 10) | 0.26 | A row every third or fourth step |
| 90 | 1.5 | One row, then two, then one... |
| 2000 | 33 | The piece reaches the stack on the step it spawns |

That last line is why `fall` loops. Above 60 rows a second a step can owe more
than one row, and the loop pays them off one at a time, stopping as soon as a
row doesn't fit. When it stops, the bank is emptied, so a piece that lands
doesn't carry a debt of rows over to the next one.

`updateLock` then asks whether the piece is resting on something, which is
just "would it fit one row lower?". If not, the phase is `falling`. If so, it's
`locking`, and the lock timer runs.

## The lock delay

A piece doesn't lock the moment it lands. It waits `lock_delay` (half a second)
first, and during that time you can still slide it sideways or turn it, to
tuck it under an overhang or fix a last-moment mistake. That half second is
one of the most important numbers in the game. Without it, a piece that's
falling at level 15 locks the instant it touches anything and the game feels
like it's cheating.

A lock delay needs one more rule. If any move restarts the timer, a player can
turn a piece on the floor forever and the game never moves on. So the board
allows `max_lock_resets` (15) restarts per piece, and then the timer keeps
running whatever you do:

@snippet tetris/lib/src/tetris/board.cpp lock_reset

There's a second way to get your resets back, and it's in `tryMove` on the
previous page: when a piece falls to a row lower than any it has reached
before, the timer and the reset count both start over. That's what makes
sliding along a jagged stack feel right. The piece steps down a ledge, and it's
effectively a new landing.

Here's a piece that lands, gets nudged twice, and then is left alone:

@htmlonly
<svg width="600" height="210" viewBox="0 0 600 210" xmlns="http://www.w3.org/2000/svg" font-family="Helvetica, Arial, sans-serif" font-size="11">
  <defs>
    <marker id="tetris_arrow" markerWidth="8" markerHeight="8" refX="7" refY="4" orient="auto"><path d="M0,0 L8,4 L0,8 z" fill="currentColor"/></marker>
  </defs>
  <line x1="40" y1="160" x2="580" y2="160" stroke="currentColor" marker-end="url(#tetris_arrow)"/>
  <line x1="40" y1="160" x2="40" y2="30" stroke="currentColor" marker-end="url(#tetris_arrow)"/>
  <text x="4" y="24" fill="currentColor">lock timer</text>
  <text x="560" y="178" fill="currentColor">time</text>
  <line x1="40" y1="60" x2="570" y2="60" stroke="#E5322D" stroke-dasharray="5,4"/>
  <text x="440" y="54" fill="#E5322D">lock_delay = 0.5 s</text>
  <polyline points="40,160 160,88 160,160 280,88 280,160 480,60" fill="none" stroke="currentColor" stroke-width="2"/>
  <circle cx="480" cy="60" r="6" fill="#E5322D"/>
  <text x="490" y="84" fill="#E5322D">locks</text>
  <g fill="currentColor">
    <text x="22" y="178">0</text><text x="148" y="178">0.3 s</text><text x="268" y="178">0.6 s</text><text x="468" y="178">1.1 s</text>
    <text x="44" y="196">lands</text>
    <text x="110" y="196">moved: reset 1 of 15</text>
    <text x="236" y="196">turned: reset 2 of 15</text>
  </g>
</svg>
@endhtmlonly

While the piece is in the air the timer doesn't run, and it isn't cleared
either. Slide a piece off a ledge and onto the stack a row lower and it gets a
fresh start because the row is new; slide it off and back onto the same row
and it carries on from where it was.

## Locking, and the two ways to lose

@snippet tetris/lib/src/tetris/board.cpp lock

Locking copies the piece's four cells into `m_well`, kind plus one. From then
on it's part of the stack and the piece variable is free for the next one. The
board fires `piece_locked` with the rows the piece was soft dropped and hard
dropped, so the rules can award points for them, and then it checks for full
rows.

The game ends in one of two places:

| Name | When | Where the board checks |
|---|---|---|
| Block out | A new piece overlaps the stack where it spawns | `spawn()` |
| Lock out | A piece locks with part of it above row 19 | `lock()` |

Both set `phase` to `over` and fire `game_over` once. In `over`, the board
paints every settled cell gray and ignores every request except `restart`.

\note Commercial games keep a buffer of hidden rows above the visible twenty,
so a piece that sticks out over the top on a nearly full board can still be
saved. We don't: `fits()` lets a piece turn into the open air above the well,
but if it locks there, the game is over. It makes the end come slightly sooner
than you might expect on a very tall stack.

## Clearing full rows

A row is full when all ten of its cells are. `lock()` marks every full row in
`m_full_rows`, fires `lines_cleared` with how many there were (one to four), and
switches to `clearing`. Nothing moves yet. For `clear_delay` seconds the full
rows blink white, so the player sees what they did; that's the
`Phase::clearing` block in `paint()`. Then the rows go:

@snippet tetris/lib/src/tetris/board.cpp compact

This is the one algorithm on the page that's worth slowing down for. Two row
counters start at the floor. `read` visits every row in order. `write` is where
the next surviving row belongs. A full row is skipped, so `write` falls behind
`read` by one for every full row passed, and each surviving row is copied down
by exactly that many rows. Here it is on a well five cells wide:

```
                  before                      what happens                after
 row 5     .  .  #  .  .                read 5 -> write 3            .  .  .  .  .
 row 4     #  #  #  #  #   full         skipped                      .  .  .  .  .
 row 3     .  #  #  .  #                read 3 -> write 2            .  .  #  .  .
 row 2     #  #  #  #  #   full         skipped                      .  #  #  .  #
 row 1     #  .  #  #  #                read 1 -> write 1 (no copy)  #  .  #  #  #
 row 0     #  #  .  #  #                read 0 -> write 0 (no copy)  #  #  .  #  #
                                         rows 4 and 5 filled empty
```

It's one pass over twenty rows, it needs no second buffer (a row is only ever
copied downwards, onto a row that's already been read), and rows keep their
order. When `read` runs off the top, everything from `write` up is new empty
sky.

Notice what it doesn't do. In the result, the cell in column 1 of row 2 sits
right over the hole in row 1, and it stays there. Rows move down as whole rows, and anything hanging over a gap
stays hanging. That's how the genre has always worked, and it's why the stack
can have holes you need to dig out.

Then `fixedTick` spawns the next piece and the cycle starts over.

## Try it

Press **F5** and play. This is the whole game without the rules: pieces fall,
lock, and clear, but nothing keeps score and the speed never changes. Complete
a row and watch it flash before it goes.

@image html tutorial_tetris_clearing.svg "Four rows caught mid-clear, lit white (1), while Phase reads Clearing (2). The score displays come from a later chapter"

Then change the timing while it plays. Select `Board` and:

- set **Clear Delay** to 1.5 and clear a row, to see the flash slowly;
- set **Lock Delay** to 3 and land a piece, then keep pressing left and right:
  after 15 moves the timer stops restarting and the piece locks while you're
  still pressing;
- set **Max Lock Resets** to 0 and the piece locks half a second after it
  lands, whatever you do.

Watch **Phase** while you do it. It's the state machine above, live.

Next: @ref tutorial_tetris_rules

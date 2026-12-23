@page tutorial_tetris_polish 6. Polish, and where to go next

@tableofcontents

The game works. This last page is about the details that decide whether it's
pleasant: the ghost piece, the half-dozen numbers that set how it feels, and an
honest list of what a commercial game does that ours doesn't. Then the
finished project, and where to take it.

## The ghost piece

Look at the bottom of the well while a piece falls and you'll see a dark copy
of it where it would land. That's the ghost, and it's on by default. It turns
hard drop from a guess into a decision, which is why every modern game in the
genre has one.

It costs the board almost nothing, because it's only paint. In `paint()`, after
the settled cells and before the falling piece:

```cpp
if (ghost) {
	Piece landing = m_piece;
	while (true) {
		Piece below = landing;
		--below.row;
		if (!fits(below)) {
			break;
		}
		landing = below;
	}
	for (Cell c : cellsOf(landing)) {
		if (c.row < k_rows && want[index(c.column, c.row)] == 0) {
			want[index(c.column, c.row)] = code(look_ghost, m_piece.kind);
		}
	}
}
```

It's the hard drop without the drop: slide a copy of the piece down until the
next row doesn't fit, and mark those cells with the ghost look, the piece's
color at 30 % brightness. Only empty cells get it, and the falling piece is
painted after it, so where the two overlap (just before landing) you see the
piece. Untick **Ghost** on the board to turn it off.

@image html tutorial_tetris_ghost.svg "A blue J piece falling, and its dark ghost on the floor where it will land"

The ghost changes whenever the piece moves sideways or turns, which makes it
the biggest source of repainted cubes in an ordinary step. It's still eight
cubes, not two hundred, thanks to the diff against `m_painted`.

## The numbers that decide how it feels

Almost everything about how the game feels comes down to these. All of them
can be changed while the game runs, on the board's card or a script's card, and
all of them go back to the scene's values when you stop.

| Setting | Where | Default | What it changes | Try |
|---|---|---|---|---|
| `repeat_delay` | controls.lua | 0.17 s | How long a held key waits before it repeats. Too short and taps move two columns | 0.1 to 0.25 |
| `repeat_interval` | controls.lua | 0.05 s | Time between repeats. 0.02 slides across the well in a fifth of a second | 0.02 to 0.1 |
| `soft_drop_speed` | controls.lua | 20 rows/s | How fast Down drops a piece | 10 to 60 |
| `lock_delay` | Board | 0.5 s | Time to adjust a piece after it lands. The single biggest difference between "fair" and "cheap" | 0.3 to 1 |
| `max_lock_resets` | Board | 15 | How long a player can stall by moving a landed piece | 10 to 20 |
| `clear_delay` | Board | 0.3 s | How long full rows flash. Longer is clearer, shorter keeps the pace up | 0 to 0.5 |
| `start_level` | game.lua | 1 | Where the speed curve starts | 1 to 15 |
| `cell_size` | Board | 0.92 m | The gap between cells. Only read when the pool is made | 0.8 to 1 |

If you change one thing, make it `lock_delay`. Play a few minutes at level 10
with 0.2, then with 0.8, and you'll know more about game feel than any page
can tell you.

## What we left out

The commercial games follow a long design guideline, and ours stops well
short of it. Here's where, so you know what's missing rather than finding
out from a player:

| Feature | The guideline | This game |
|---|---|---|
| Rotation | Super Rotation System: per-piece kick tables, five tests per turn | Four kicks for every piece, two more for the I |
| Hold | Swap the falling piece into a hold slot, once per piece | Not there |
| Preview | Usually three to six pieces ahead | One |
| Hidden rows | 20 more rows above the visible ones, pieces spawn there | None; locking above the top ends the game |
| T-spins, combos, back-to-back bonuses | Extra points for turning a T into a slot, for clears in a row | Only rows and drops count |
| Pause | Yes | No, but see below |
| Rows above a hole | Same as ours: rows drop as whole rows | Same |

None of those are hard to add, and the board's shape makes most of them local
changes. The next section sketches a few.

## The finished project

```
tetris/
  tetris.toast                 manifest: depends on ../renderer_editor and ../input
  config/gameplay.toml         start scene: assets://well.tnode
  assets/
    well.tnode                 the scene (and its .meta)
    scripts/controls.lua       keyboard, auto-repeat; on the Board
    scripts/game.lua           score, levels, digits, preview, restart; on the root
  lib/
    xmake.lua                  builds the game's C++
    src/game_extension.cpp     the extension class (it only says hello)
    src/tetris/board.hpp, .cpp tetris::Board
```

All of it is in `docs/examples/tetris/`. CI builds `lib/` with both extensions
on every change: `xmake docs -P docs/xmake examples tetris`.

## Going further

### Hold

Give the board a `[[Reflect, ReadOnly]] i32 held_piece = -1`, a `bool` that says
whether this piece has already been swapped, and one more `Command`. A `hold()`
request, when it's allowed, swaps the falling piece's kind with `held_piece`
(or with `next_piece` the first time) and re-spawns it at the top with fresh
timers. The `spawn` code is most of it already. Then a second four-cube preview
in `game.lua`, built exactly like `Next`, shows what's held, and a key in
`controls.lua` calls `self:hold()`.

### Pause

Bind `p` and call `Time.pause()` and `Time.resume()` from `game.lua`. Fixed
steps stop while the game is paused, so the board freezes with nothing else to
do. `Time.delta()` is 0, so the controls' repeat timers stop too. Ticks still
run, which is what lets the script see the key that unpauses. @ref manual_time
explains what pausing does and doesn't stop.

### Gamepads, with toast-input

Mini Input knows keys and mouse buttons and nothing more. toast-input, the
input extension most Toast Engine games use, adds gamepads, bindings kept in action
assets, and triggers. One of those triggers, pulse, repeats while a
button is held, which could replace the hand-made auto-repeat in
`controls.lua`. The end of @ref tutorial_input compares the two systems.
Switching is a manifest change and a rewrite of `controls.lua`; the board
doesn't care where its `move` calls come from.

### A real renderer, with mafia-voxels

The tutorial renderer is flat by design. mafia-voxels is the Vulkan renderer
the bigger games use, with lights, shadows, global illumination and post
processing, and @ref tutorial_coin_rush shows a scene built on it.

Moving the board over is less work than you'd think, because the board never
names a renderer type in its code. It's not quite a one-field change, though.
`cell_type` can be any 3D node type, but `paint()` sets a field called
`color`, and mafia-voxels' `voxel::MeshNode` draws a mesh asset with a
material instead. So you'd give the board a cube mesh and seven materials, one
per piece kind, as reflected fields, and `paint()` would set the material where
it sets the color today. The digits in `game.lua` change the same way. The
pool, the diff against `m_painted` and everything above it stay exactly as
they are.

### Sound

toast-fmod's emitter node has a reflected `play()` method, so you can connect
the board's `lines_cleared` signal to an emitter in the **Signals** tab with no
code at all, and do the same for `piece_locked` with a softer sound.

### Ship it

@ref tutorial_shipping turns the project into a folder that runs on its own in
the player, without the editor.

## The systems this leaned on

| Topic | Page |
|---|---|
| Fixed steps, pause and time scale | @ref manual_time |
| The frame, its phases, and what runs on which thread | @ref manual_ticking |
| `[[Reflect]]`, methods, signals and every attribute | @ref manual_reflection |
| Signals from C++ | @ref manual_signals |
| Every script callback and when it runs, in the editor too | @ref scripting_lifecycle |
| Script variables and their annotations | @ref scripting_vars |
| Calling other nodes from Lua | @ref scripting_nodes_calls |
| Signals and events from Lua | @ref scripting_events |
| What a hot reload of a script replays | @ref scripting_overview_hot_reload |
| The project folder and its manifest | @ref tutorial_game_project |
| Play, Simulate and what F5 does | @ref editor_manual_play |

Next: @ref tutorials

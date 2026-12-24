/**
 * @file board.hpp
 * @brief Make a game: Tetris. The well, the falling piece and every rule about how pieces move and lock.
 *
 * The well is 10 columns by 20 rows of plain data. The board draws it with a pool of 200 cube nodes it
 * creates once, as its own children, and recolors or hides them when something changes. It never makes
 * or destroys a node while the game runs.
 *
 * Coordinates: column 0 is the left wall, row 0 the floor, so "down" is row - 1. The board's children sit
 * in its local X-Z plane (Toast Engine is Z-up and the camera looks down +Y), one meter per cell.
 */

#pragma once

#include <array>
#include <mutex>
#include <random>
#include <string>
#include <toast/events/signals.hpp>
#include <toast/world/box.hpp>
#include <toast/world/node_3d.hpp>
#include <vector>

namespace tetris {

// [phase]
/// What the board is doing. Lua reads it as a number, in this order.
enum class Phase : i32 {
	off,         ///< Not started: in the editor, or before begin.
	falling,     ///< The piece has room below it and gravity pulls it down.
	locking,     ///< The piece rests on something; the lock timer runs.
	clearing,    ///< Full rows flash for clear_delay, then the rows above drop.
	over,        ///< A new piece didn't fit. Only restart() does anything.
};

// [phase]

// [class]
/// The playing field. Give it a Camera that looks at it; the cells are created at play time.
class [[ToastNode, Icon("Rectangle"), Color("Magenta"), Game]] TETRIS_API Board : public toast::Node3D {
public:
	// [fields]
	/// Rows per second the piece falls on its own. The rules script raises it every level.
	[[Reflect, Unit("rows/s"), Range(0, 3000)]]
	f32 gravity = 1.0F;

	/// How long a piece may rest on the stack before it locks.
	[[Reflect, Unit("s"), Range(0, 5)]]
	f32 lock_delay = 0.5F;

	/// How many times moving or rotating a resting piece may restart its lock timer.
	[[Reflect, Range(0, 100)]]
	i32 max_lock_resets = 15;

	/// How long full rows flash before they're removed.
	[[Reflect, Unit("s"), Range(0, 2)]]
	f32 clear_delay = 0.3F;

	/// Draw a faint copy of the piece where a hard drop would put it.
	[[Reflect]]
	bool ghost = true;

	/// Seed for the piece order. 0 picks a new one every game.
	[[Reflect]]
	i32 seed = 0;

	/// Node type of the cell pool. Anything with a `color` field (vec4) works.
	[[Reflect]]
	std::string cell_type = "edr::Cube";

	/// Size of a cell cube; under 1 leaves a gap between cells.
	[[Reflect, Unit("m"), Range(0.1, 1)]]
	f32 cell_size = 0.92F;

	/// What the board is doing right now.
	[[Reflect, ReadOnly, Enum("Off", "Falling", "Locking", "Clearing", "Over")]]
	Phase phase = Phase::off;

	/// The piece after the one that's falling: 0 to 6, in the order I O T S Z J L.
	[[Reflect, ReadOnly]]
	i32 next_piece = 0;
	// [fields]

	// [signals]
	/// Fires after rows are found full, with how many (1 to 4), before they flash.
	signals::Signal<i32> lines_cleared;

	/// Fires when a piece locks. Arguments: rows it was soft dropped, rows it was hard dropped.
	signals::Signal<i32, i32> piece_locked;

	/// Fires once when a new piece has nowhere to go.
	signals::Signal<> game_over;
	// [signals]

	// [commands]
	/// Shifts the piece one column: negative is left, positive right.
	[[Reflect]]
	void move(i32 direction);

	/// Turns the piece a quarter turn: positive is clockwise, negative counterclockwise.
	[[Reflect]]
	void rotate(i32 direction);

	/// Moves the piece down one row now, if it fits.
	[[Reflect]]
	void softDrop();

	/// Drops the piece as far as it goes and locks it.
	[[Reflect]]
	void hardDrop();

	/// Empties the well and starts a new game.
	[[Reflect]]
	void restart();
	// [commands]

	/**
	 * @brief Returns the four cells of a piece in its spawn orientation, in its own little box.
	 * @param kind 0 to 6, as in next_piece. Anything else gives an empty list.
	 * @return Column and row of each cell, x right and y up, both from 0.
	 */
	[[Reflect]]
	auto pieceCells(i32 kind) const -> std::vector<glm::vec2>;

	/**
	 * @brief Returns the color the board paints a piece kind with.
	 * @param kind 0 to 6, as in next_piece.
	 * @return The color, alpha 1; gray for an unknown kind.
	 */
	[[Reflect]]
	auto pieceColor(i32 kind) const -> glm::vec4;

	static constexpr i32 k_columns = 10;    ///< Width of the well in cells.
	static constexpr i32 k_rows = 20;       ///< Height of the well in cells.

private:
	/// One request from move(), rotate() and friends, waiting for the next fixed step.
	enum class Command : u8 {
		left,
		right,
		rotate_cw,
		rotate_ccw,
		soft_drop,
		hard_drop,
		restart,
	};

	/// A cell position in the well.
	struct Cell {
		i32 column = 0;
		i32 row = 0;
	};

	/// The falling piece: which one, which way round, and where the bottom-left of its box is.
	struct Piece {
		i32 kind = 0;
		i32 rotation = 0;    ///< Quarter turns clockwise from spawn, 0 to 3.
		i32 column = 0;
		i32 row = 0;
	};

	void begin();
	void fixedTick();

	/// Queues a request for the next fixed step. Safe from any thread.
	void push(Command command);
	/// Carries out the queued requests, in order. Main thread, from fixedTick().
	void runCommands();
	/// Empties the well, reseeds the bag and spawns the first piece.
	void startGame();

	/// The four cells a piece covers in the well; may include rows above the top.
	auto cellsOf(const Piece& piece) const -> std::array<Cell, 4>;
	/// Whether a piece is inside the walls and floor and clear of the stack.
	auto fits(const Piece& piece) const -> bool;
	/// Moves the falling piece if it fits there. Returns true if it moved.
	auto tryMove(i32 columns, i32 rows) -> bool;
	/// Turns the falling piece a quarter turn, trying each kick. Returns true if it turned.
	auto tryRotate(i32 direction) -> bool;
	/// Whether the falling piece rests on the floor or the stack.
	auto grounded() const -> bool;
	/// Restarts the lock timer after a move or turn, if the piece rests and has resets left.
	void onMovedWhileResting();

	/// Deals the next kind from the 7-bag, refilling and shuffling it when it's empty.
	auto takeFromBag() -> i32;
	/// Makes next_piece the falling piece at the top, or ends the game if it doesn't fit.
	void spawn();
	/// Applies gravity for one step.
	void fall(f32 step);
	/// Switches between falling and locking, and locks the piece when its timer runs out.
	void updateLock(f32 step);
	/// Writes the piece into the well, then ends the game, starts a clear or spawns the next one.
	void lock(i32 hard_rows);
	/// Drops every row above a full one down, in one pass from the floor.
	void removeFullRows();

	/// Creates the cube pool as children. Leaves m_cells empty if cell_type can't be made.
	void createCells();
	/// Recolors or hides the cubes whose cell changed since the last call.
	void paint();

	std::array<u8, k_columns * k_rows> m_well {};    ///< 0 is empty, otherwise piece kind + 1. Row-major from the floor.
	Piece m_piece;                                   ///< The falling piece; only meaningful while phase is falling or locking.
	std::array<i32, 7> m_bag {};                     ///< A shuffled set of the seven kinds, dealt from the front.
	i32 m_bag_left = 0;                              ///< How many are still in m_bag.
	std::mt19937 m_random;                           ///< Shuffles the bag; seeded in startGame().

	f32 m_fall = 0.0F;                               ///< Fraction of a row gravity has built up.
	f32 m_lock_timer = 0.0F;                         ///< Seconds the piece has rested since the last reset.
	i32 m_lock_resets = 0;                           ///< Resets used by this piece.
	i32 m_lowest_row = 0;                            ///< Lowest row this piece has reached; reaching a new one refills the resets.
	i32 m_soft_rows = 0;                             ///< Rows this piece was soft dropped, for piece_locked.
	f32 m_clear_timer = 0.0F;                        ///< Seconds the full rows have been flashing.
	std::array<bool, k_rows> m_full_rows {};         ///< Rows flashing during Phase::clearing.

	std::vector<toast::Box<toast::Node3D>> m_cells;    ///< The cube pool, k_columns * k_rows, same order as m_well.
	std::vector<u16> m_painted;                        ///< What each cube shows now, so paint() only touches changes.

	std::mutex m_commands_mutex;                       ///< Guards m_commands: scripts push from worker threads.
	std::vector<Command> m_commands;                   ///< Requests waiting for the next fixed step, oldest first.
};

// [class]

}

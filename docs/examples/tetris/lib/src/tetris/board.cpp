/**
 * @file board.cpp
 * @brief Make a game: Tetris. Pieces, the 7-bag, rotation with kicks, gravity, lock delay and line clears.
 */

#include "tetris/board.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <toast/accumulator.hpp>
#include <toast/log.hpp>

namespace tetris {

namespace _detail {

// [shapes]
/// A cell of a piece, counted from the bottom-left of the piece's box.
struct Offset {
	i32 x = 0;
	i32 y = 0;
};

/// One piece kind: the size of the square box it turns in, and its four cells at spawn.
struct Shape {
	i32 box = 3;
	std::array<Offset, 4> cells;
};

// in the order of Board::next_piece: I O T S Z J L. Rows go up, so the second row of a box is y = 1.
// clang-format off
constexpr std::array<Shape, 7> k_shapes = {{
	{4, {{{0, 2}, {1, 2}, {2, 2}, {3, 2}}}},    // I
	{2, {{{0, 0}, {1, 0}, {0, 1}, {1, 1}}}},    // O
	{3, {{{0, 1}, {1, 1}, {2, 1}, {1, 2}}}},    // T
	{3, {{{0, 1}, {1, 1}, {1, 2}, {2, 2}}}},    // S
	{3, {{{0, 2}, {1, 2}, {1, 1}, {2, 1}}}},    // Z
	{3, {{{0, 2}, {0, 1}, {1, 1}, {2, 1}}}},    // J
	{3, {{{2, 2}, {0, 1}, {1, 1}, {2, 1}}}},    // L
}};
// clang-format on

const std::array<glm::vec4, 7> k_colors = {
  glm::vec4(0.30F, 0.85F, 0.95F, 1.0F),    // I cyan
  glm::vec4(0.95F, 0.85F, 0.30F, 1.0F),    // O yellow
  glm::vec4(0.70F, 0.40F, 0.90F, 1.0F),    // T purple
  glm::vec4(0.45F, 0.85F, 0.40F, 1.0F),    // S green
  glm::vec4(0.95F, 0.35F, 0.35F, 1.0F),    // Z red
  glm::vec4(0.30F, 0.50F, 0.95F, 1.0F),    // J blue
  glm::vec4(0.98F, 0.60F, 0.25F, 1.0F),    // L orange
};
// [shapes]

// [kicks]
// Where to try a rotated piece when it doesn't fit where it is: in place, one column either way,
// one row up (a floor kick). The I piece is four long, so it may also need two columns.
// clang-format off
constexpr std::array<Offset, 4> k_kicks = {{{0, 0}, {-1, 0}, {1, 0}, {0, 1}}};
constexpr std::array<Offset, 2> k_long_kicks = {{{-2, 0}, {2, 0}}};
// clang-format on
constexpr i32 k_kind_i = 0;
// [kicks]

/// What a cube shows, packed as look << 8 | kind so paint() can compare one number per cell.
enum Look : u16 {
	look_empty = 0,
	look_solid = 1,
	look_ghost = 2,
	look_flash = 3,
	look_dead = 4,
};

/// m_painted's value for a cube nobody has painted yet; differs from every real code.
constexpr u16 k_unpainted = 0xFFFF;

/// Packs a look and a piece kind (0 to 6) into one paint code.
static constexpr auto code(Look look, i32 kind) -> u16 {
	return static_cast<u16>((look << 8) | kind);
}

/// Index into Board::m_well of a cell; the caller keeps column and row inside the well.
static auto index(i32 column, i32 row) -> usize {
	return static_cast<usize>(row * Board::k_columns + column);
}

}

using namespace _detail;

// [commands_impl]
void Board::move(i32 direction) {
	push(direction < 0 ? Command::left : Command::right);
}

void Board::rotate(i32 direction) {
	push(direction < 0 ? Command::rotate_ccw : Command::rotate_cw);
}

void Board::softDrop() {
	push(Command::soft_drop);
}

void Board::hardDrop() {
	push(Command::hard_drop);
}

void Board::restart() {
	push(Command::restart);
}

void Board::push(Command command) {
	// scripts call us from their tick, on a worker thread, while the board's data belongs to fixedTick.
	// So a call only queues the request; fixedTick (main thread, after every tick) carries it out
	const std::scoped_lock lock(m_commands_mutex);
	m_commands.push_back(command);
}

// [commands_impl]

auto Board::pieceCells(i32 kind) const -> std::vector<glm::vec2> {
	std::vector<glm::vec2> cells;
	if (kind >= 0 && kind < static_cast<i32>(k_shapes.size())) {
		for (Offset o : k_shapes[static_cast<usize>(kind)].cells) {
			cells.emplace_back(static_cast<f32>(o.x), static_cast<f32>(o.y));
		}
	}
	return cells;
}

auto Board::pieceColor(i32 kind) const -> glm::vec4 {
	if (kind >= 0 && kind < static_cast<i32>(k_colors.size())) {
		return k_colors[static_cast<usize>(kind)];
	}
	return glm::vec4(0.5F, 0.5F, 0.5F, 1.0F);
}

// [begin]
void Board::begin() {
	// begin also runs while you edit the scene. Cubes made now would be saved into it on the next Ctrl+S,
	// so the pool is only made in a game that's running
	if (playMode() == toast::PlayMode::editor) {
		return;
	}
	createCells();
	if (m_cells.empty()) {
		return;    // createCells said why; phase stays off and fixedTick does nothing
	}
	startGame();
}

void Board::createCells() {
	m_cells.clear();
	m_cells.reserve(m_well.size());
	for (i32 row = 0; row < k_rows; ++row) {
		for (i32 column = 0; column < k_columns; ++column) {
			// create() runs the cube's init and begin before it returns, so it's ready to use
			toast::Box<toast::Node3D> cube = create(cell_type).as<toast::Node3D>();
			if (!cube.exists()) {
				TOAST_WARN("Tetris", "{}: '{}' isn't a 3D node type, so there's nothing to draw the well with", name(), cell_type);
				m_cells.clear();
				return;
			}
			cube->name(std::format("Cell {} {}", column, row));
			// centered on the board: column 0 is 4.5 m left of the board's origin, row 0 9.5 m below it
			cube->position = glm::vec3(
			    static_cast<f32>(column) - static_cast<f32>(k_columns - 1) * 0.5F,
			    0.0F,
			    static_cast<f32>(row) - static_cast<f32>(k_rows - 1) * 0.5F
			);
			cube->scale = glm::vec3(cell_size);
			m_cells.push_back(cube);
		}
	}
	m_painted.assign(m_cells.size(), k_unpainted);
}

// [begin]

// [start]
void Board::startGame() {
	m_well.fill(0);
	m_full_rows.fill(false);
	m_random.seed(seed != 0 ? static_cast<u32>(seed) : std::random_device {}());
	m_bag_left = 0;
	next_piece = takeFromBag();
	spawn();
}

// [start]

// [bag]
auto Board::takeFromBag() -> i32 {
	// The 7-bag. Picking each piece at random can deal four S pieces in a row, or no I for a minute.
	// Instead we put one of each kind in a bag, shuffle it, and deal it out; when it's empty we fill
	// and shuffle a new one. Every run of seven has each piece once, so you never wait more than
	// twelve pieces for the one you need.
	if (m_bag_left == 0) {
		for (i32 i = 0; i < 7; ++i) {
			m_bag[static_cast<usize>(i)] = i;
		}
		// Fisher-Yates: walk from the back, swapping each slot with a random one at or before it.
		// Every order comes out equally likely, which a naive "swap with any slot" doesn't give you
		for (i32 i = 6; i > 0; --i) {
			std::uniform_int_distribution<i32> pick(0, i);
			std::swap(m_bag[static_cast<usize>(i)], m_bag[static_cast<usize>(pick(m_random))]);
		}
		m_bag_left = 7;
	}
	const i32 kind = m_bag[static_cast<usize>(7 - m_bag_left)];
	--m_bag_left;
	return kind;
}

// [bag]

// [spawn]
void Board::spawn() {
	const Shape& shape = k_shapes[static_cast<usize>(next_piece)];
	i32 top = 0;
	for (Offset o : shape.cells) {
		top = std::max(top, o.y);
	}

	m_piece = {.kind = next_piece, .rotation = 0, .column = (k_columns - shape.box) / 2, .row = k_rows - 1 - top};
	next_piece = takeFromBag();
	m_fall = 0.0F;
	m_lock_timer = 0.0F;
	m_lock_resets = 0;
	m_lowest_row = m_piece.row;
	m_soft_rows = 0;

	if (!fits(m_piece)) {
		// block out: the stack reaches the spawn point
		phase = Phase::over;
		game_over.fire();
		return;
	}
	phase = Phase::falling;
}

// [spawn]

// [cells]
auto Board::cellsOf(const Piece& piece) const -> std::array<Cell, 4> {
	const Shape& shape = k_shapes[static_cast<usize>(piece.kind)];
	std::array<Cell, 4> cells;
	for (usize i = 0; i < cells.size(); ++i) {
		Offset o = shape.cells[i];
		// a quarter turn clockwise inside an n by n box, with y up: (x, y) becomes (y, n - 1 - x).
		// The top-middle cell of a T, (1, 2), goes to the right-middle, (2, 1)
		for (i32 turn = 0; turn < piece.rotation; ++turn) {
			o = {o.y, shape.box - 1 - o.x};
		}
		cells[i] = {piece.column + o.x, piece.row + o.y};
	}
	return cells;
}

auto Board::fits(const Piece& piece) const -> bool {
	for (Cell c : cellsOf(piece)) {
		if (c.column < 0 || c.column >= k_columns || c.row < 0) {
			return false;    // through a wall or the floor
		}
		// above the top is open air: a piece may turn there, but locking there ends the game
		if (c.row < k_rows && m_well[index(c.column, c.row)] != 0) {
			return false;
		}
	}
	return true;
}

// [cells]

// [move]
auto Board::tryMove(i32 columns, i32 rows) -> bool {
	Piece moved = m_piece;
	moved.column += columns;
	moved.row += rows;
	if (!fits(moved)) {
		return false;
	}
	m_piece = moved;
	if (m_piece.row < m_lowest_row) {
		// a row it has never been down to: a fresh lock timer and a fresh set of resets
		m_lowest_row = m_piece.row;
		m_lock_timer = 0.0F;
		m_lock_resets = 0;
	}
	if (columns != 0) {
		onMovedWhileResting();
	}
	return true;
}

// [move]

// [rotate]
auto Board::tryRotate(i32 direction) -> bool {
	Piece turned = m_piece;
	turned.rotation = (turned.rotation + (direction > 0 ? 1 : 3)) % 4;

	// Try the turned piece in place first, then nudged by each kick in order, and take the first that
	// fits. That's what lets you turn a piece that's flat against a wall or sitting on the stack
	auto attempt = [&](Offset kick) {
		Piece candidate = turned;
		candidate.column += kick.x;
		candidate.row += kick.y;
		if (!fits(candidate)) {
			return false;
		}
		m_piece = candidate;
		onMovedWhileResting();
		return true;
	};
	for (Offset kick : k_kicks) {
		if (attempt(kick)) {
			return true;
		}
	}
	if (m_piece.kind == k_kind_i) {
		for (Offset kick : k_long_kicks) {
			if (attempt(kick)) {
				return true;
			}
		}
	}
	return false;
}

// [rotate]

// [lock_reset]
void Board::onMovedWhileResting() {
	// Moving or turning a piece that rests on the stack gives you the full lock delay again, so you can
	// slide it under an overhang. Only max_lock_resets times, though: without a limit you could spin a
	// piece on the floor forever and the game would never move on
	if (phase == Phase::locking && m_lock_resets < max_lock_resets) {
		m_lock_timer = 0.0F;
		++m_lock_resets;
	}
}

auto Board::grounded() const -> bool {
	Piece below = m_piece;
	--below.row;
	return !fits(below);
}

// [lock_reset]

// [run_commands]
void Board::runCommands() {
	std::vector<Command> commands;
	{
		const std::scoped_lock lock(m_commands_mutex);
		commands.swap(m_commands);
	}

	for (Command command : commands) {
		if (command == Command::restart) {
			startGame();
			continue;
		}
		if (phase != Phase::falling && phase != Phase::locking) {
			continue;    // no piece in play: between pieces, or the game is over
		}
		switch (command) {
			case Command::left: tryMove(-1, 0); break;
			case Command::right: tryMove(1, 0); break;
			case Command::rotate_cw: tryRotate(1); break;
			case Command::rotate_ccw: tryRotate(-1); break;
			case Command::soft_drop:
				if (tryMove(0, -1)) {
					++m_soft_rows;
				}
				break;
			case Command::hard_drop: {
				i32 rows = 0;
				while (tryMove(0, -1)) {
					++rows;
				}
				lock(rows);
				return;    // anything queued after a hard drop was meant for the piece that just locked
			}
			default: break;
		}
	}
}

// [run_commands]

// [fixed_tick]
void Board::fixedTick() {
	if (phase == Phase::off) {
		return;
	}
	// fixedDelta, not Time::delta(): this runs 0, 1 or more times a frame, always one step long
	const f32 step = static_cast<f32>(toast::Accumulator::fixedDelta());

	runCommands();

	switch (phase) {
		case Phase::falling:
		case Phase::locking:
			fall(step);
			updateLock(step);
			break;
		case Phase::clearing:
			m_clear_timer += step;
			if (m_clear_timer >= clear_delay) {
				removeFullRows();
				spawn();
			}
			break;
		default: break;
	}

	paint();
}

// [fixed_tick]

// [gravity]
void Board::fall(f32 step) {
	// Gravity is in rows per second, so most steps move the piece a fraction of a row. We bank the
	// fractions and move a whole row each time the bank reaches one. Above 60 rows/s a step can move
	// several rows, which is why it's a loop
	m_fall += gravity * step;
	while (m_fall >= 1.0F) {
		m_fall -= 1.0F;
		if (!tryMove(0, -1)) {
			m_fall = 0.0F;    // landed; don't carry a backlog into the next piece
			break;
		}
	}
}

void Board::updateLock(f32 step) {
	if (!grounded()) {
		phase = Phase::falling;    // slid off a ledge: the timer waits, it doesn't reset
		return;
	}
	phase = Phase::locking;
	m_lock_timer += step;
	if (m_lock_timer >= lock_delay) {
		lock(0);
	}
}

// [gravity]

// [lock]
void Board::lock(i32 hard_rows) {
	bool outside = false;
	for (Cell c : cellsOf(m_piece)) {
		if (c.row >= k_rows) {
			outside = true;
		} else {
			m_well[index(c.column, c.row)] = static_cast<u8>(m_piece.kind + 1);
		}
	}
	piece_locked.fire(m_soft_rows, hard_rows);

	if (outside) {
		// lock out: part of the piece came to rest above the well
		phase = Phase::over;
		game_over.fire();
		return;
	}

	i32 full = 0;
	for (i32 row = 0; row < k_rows; ++row) {
		bool all = true;
		for (i32 column = 0; column < k_columns && all; ++column) {
			all = m_well[index(column, row)] != 0;
		}
		m_full_rows[static_cast<usize>(row)] = all;
		full += all ? 1 : 0;
	}

	if (full > 0) {
		phase = Phase::clearing;
		m_clear_timer = 0.0F;
		lines_cleared.fire(full);
		return;
	}
	spawn();
}

// [lock]

// [compact]
void Board::removeFullRows() {
	// Two row counters walk up from the floor. `read` visits every row; `write` is where the next row
	// that survives goes. A full row is skipped, so each row above it is copied down by one row for
	// every full row underneath it. One pass, no extra buffer, and the rows keep their order
	i32 write = 0;
	for (i32 read = 0; read < k_rows; ++read) {
		if (m_full_rows[static_cast<usize>(read)]) {
			continue;
		}
		if (write != read) {
			std::copy_n(&m_well[index(0, read)], k_columns, &m_well[index(0, write)]);
		}
		++write;
	}
	// what's left at the top is empty sky
	std::fill(m_well.begin() + static_cast<std::ptrdiff_t>(index(0, write)), m_well.end(), u8 {0});
	m_full_rows.fill(false);
}

// [compact]

// [paint]
void Board::paint() {
	if (m_cells.size() != m_well.size()) {
		return;
	}

	// first work out what every cell should show...
	std::array<u16, k_columns * k_rows> want {};
	const Look settled = phase == Phase::over ? look_dead : look_solid;
	for (usize i = 0; i < m_well.size(); ++i) {
		if (m_well[i] != 0) {
			want[i] = code(settled, m_well[i] - 1);
		}
	}

	if (phase == Phase::clearing) {
		// full rows blink white about eight times a second until they go
		const bool bright = std::fmod(m_clear_timer, 0.12F) < 0.06F;
		for (i32 row = 0; row < k_rows; ++row) {
			if (m_full_rows[static_cast<usize>(row)] && bright) {
				for (i32 column = 0; column < k_columns; ++column) {
					want[index(column, row)] = code(look_flash, 0);
				}
			}
		}
	}

	if (phase == Phase::falling || phase == Phase::locking) {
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
		for (Cell c : cellsOf(m_piece)) {
			if (c.row < k_rows) {
				want[index(c.column, c.row)] = code(look_solid, m_piece.kind);
			}
		}
	}

	// ...then touch only the cubes whose look changed. Most steps that's the four cells the piece
	// left and the four it moved to, not all two hundred
	for (usize i = 0; i < want.size(); ++i) {
		if (want[i] == m_painted[i] || !m_cells[i].exists()) {
			continue;
		}
		m_painted[i] = want[i];
		const auto look = static_cast<Look>(want[i] >> 8);
		const glm::vec4 base = pieceColor(want[i] & 0xFF);
		toast::Node3D& cube = *m_cells[i];
		switch (look) {
			case look_empty: cube.enabled(false); continue;
			case look_solid: cube.set("color", base); break;
			case look_ghost: cube.set("color", glm::vec4(glm::vec3(base) * 0.3F, 1.0F)); break;
			case look_flash: cube.set("color", glm::vec4(1.0F)); break;
			case look_dead: cube.set("color", glm::vec4(0.35F, 0.35F, 0.38F, 1.0F)); break;
		}
		cube.enabled(true);
	}
}

// [paint]

}

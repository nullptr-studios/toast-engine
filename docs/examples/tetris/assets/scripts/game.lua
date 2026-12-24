-- Make a game: Tetris. The rules. Lives on the scene's root: counts the score
-- from the board's signals, speeds the board up every ten lines, draws the
-- score, level, line count and next piece out of cubes, and starts a new game
-- when you press Enter after losing.
local M = {}

-- [vars]
M.board = tetris.Board

---@range 1 20
M.start_level = 1

-- read-only: watch them in the inspector while you play
---@readonly
M.score = 0

---@readonly
M.level = 1

---@readonly
M.lines = 0

-- waiting: not started (edit mode, or no board to play with)
---@readonly
---@enum waiting playing over
M.state = "waiting"
-- [vars]

-- [rules]
-- points for clearing 1, 2, 3 or 4 rows with one piece; multiplied by the level
local line_points = { 100, 300, 500, 800 }

-- how fast pieces fall at a level, in rows per second. A second per row at
-- level 1, and every level after that is at least a quarter faster than the last
local function gravityFor(level)
	local seconds_per_row = (0.8 - (level - 1) * 0.007) ^ (level - 1)
	return 1 / seconds_per_row
end
-- [rules]

-- [digits]
local cube_type = "edr::Cube"
local unlit = vec4(0.12, 0.12, 0.14, 1)

-- a digit is 1 m wide and 2 m tall; each segment's center and size, in the classic a to g order
local segment_places = {
	a = { vec3(0, 0, 1), vec3(0.8, 0.2, 0.2) },        -- top
	b = { vec3(0.5, 0, 0.5), vec3(0.2, 0.2, 0.8) },    -- top right
	c = { vec3(0.5, 0, -0.5), vec3(0.2, 0.2, 0.8) },   -- bottom right
	d = { vec3(0, 0, -1), vec3(0.8, 0.2, 0.2) },       -- bottom
	e = { vec3(-0.5, 0, -0.5), vec3(0.2, 0.2, 0.8) },  -- bottom left
	f = { vec3(-0.5, 0, 0.5), vec3(0.2, 0.2, 0.8) },   -- top left
	g = { vec3(0, 0, 0), vec3(0.8, 0.2, 0.2) },        -- middle
}

-- which segments light up for each digit
local glyphs = { [0] = "abcdef", "bc", "abdeg", "abcdg", "bcfg", "acdfg", "acdefg", "abc", "abcdefg", "abcdfg" }

-- `count` cubes under `anchor`. A hot reload of this script runs begin again, so
-- cubes an earlier run made are reused instead of piling up new ones on top
local function cubesUnder(anchor, count)
	local cubes = anchor:getChildren()
	for i = #cubes + 1, count do
		cubes[i] = anchor:create(cube_type)
	end
	return cubes
end

-- builds `count` digits of seven segments each under `anchor`, centered on it
local function makeDisplay(anchor, count, color)
	local display = { color = color, digits = {} }
	if not anchor then
		return display
	end
	local cubes = cubesUnder(anchor, count * 7)
	local used = 0
	for i = 1, count do
		local x = (i - (count + 1) / 2) * 1.5
		local digit = {}
		for name, place in pairs(segment_places) do
			used = used + 1
			local cube = cubes[used]
			cube.position = vec3(x, 0, 0) + place[1]
			cube.scale = place[2]
			cube.color = unlit
			digit[name] = cube
		end
		display.digits[i] = digit
	end
	return display
end

-- shows a number, right-aligned; leading zeros stay dark, and a number too big shows as all nines
local function show(display, value)
	local count = #display.digits
	local largest = 1
	for _ = 1, count do
		largest = largest * 10
	end
	value = math.max(0, math.min(value, largest - 1))
	for i = count, 1, -1 do
		local blank = value == 0 and i < count
		local glyph = glyphs[value % 10]
		value = value // 10
		for name, cube in pairs(display.digits[i]) do
			local on = not blank and glyph:find(name, 1, true) ~= nil
			cube.color = on and display.color or unlit
		end
	end
end
-- [digits]

-- [preview]
-- four cubes are enough: every piece has exactly four cells
local function makePreview(anchor)
	if not anchor then
		return {}
	end
	local cells = cubesUnder(anchor, 4)
	for _, cube in ipairs(cells) do
		cube.scale = vec3(0.92, 0.92, 0.92)
	end
	return cells
end

function M:showNext(kind)
	local cells = self.board:pieceCells(kind)
	-- center the piece on the anchor: the middle of its bounding box goes to 0, 0
	local min_x, max_x, min_y, max_y = math.huge, -math.huge, math.huge, -math.huge
	for _, c in ipairs(cells) do
		min_x, max_x = math.min(min_x, c.x), math.max(max_x, c.x)
		min_y, max_y = math.min(min_y, c.y), math.max(max_y, c.y)
	end
	local mid_x, mid_y = (min_x + max_x) / 2, (min_y + max_y) / 2
	local color = self.board:pieceColor(kind)
	for i, cube in ipairs(self._preview) do
		cube.position = vec3(cells[i].x - mid_x, 0, cells[i].y - mid_y)
		cube.color = color
	end
end
-- [preview]

-- a node slot nobody filled holds the type marker, not nil
local function assigned(value)
	return value ~= nil and not tostring(value):find("^%a+Type%(")
end

-- [begin]
-- the empty node a display is built under. The scene places them, so you can move
-- the displays around in the editor
local function anchor(self, name)
	local node = self:find(name)
	if not node or not node:exists() then
		warn(self:name() .. ": no node called " .. name .. ", so that display won't show")
		return nil
	end
	return node
end

function M:begin()
	-- begin also runs while you edit the scene, and the cubes we're about to create
	-- would be saved into it. Nothing here is worth doing outside a running game
	if self:playMode() == PlayMode.editor then
		return
	end
	if not assigned(self.board) then
		warn(self:name() .. ": no Board set, nothing to play with")
		return
	end

	minput.unbind("restart")
	minput.bind("restart", "return")
	minput.bind("restart", "r")

	self._score_display = makeDisplay(anchor(self, "Score"), 6, vec4(0.95, 0.95, 0.9, 1))
	self._level_display = makeDisplay(anchor(self, "Level"), 2, vec4(0.98, 0.6, 0.25, 1))
	self._lines_display = makeDisplay(anchor(self, "Lines"), 3, vec4(0.3, 0.75, 1, 1))
	self._preview = makePreview(anchor(self, "Next"))

	-- connect() refuses a connection that already exists, so a hot reload
	-- running this again doesn't make every line count twice
	self.board.lines_cleared:connect(self, "onLines")
	self.board.piece_locked:connect(self, "onLocked")
	self.board.game_over:connect(self, "onGameOver")
	self:newGame()
end
-- [begin]

-- [flow]
function M:newGame()
	self.score = 0
	self.lines = 0
	self.level = self.start_level
	self.board.gravity = gravityFor(self.level)
	self.state = "playing"
	self._shown_next = -1
	self:showStats()
end

function M:showStats()
	show(self._score_display, self.score)
	show(self._level_display, self.level)
	show(self._lines_display, self.lines)
end

function M:tick()
	if self.state == "waiting" then
		return
	end
	-- next_piece is one number, so polling it every frame costs nothing; redraw only when it changes
	local next_piece = self.board.next_piece
	if next_piece ~= self._shown_next then
		self._shown_next = next_piece
		self:showNext(next_piece)
	end
	if self.state == "over" and minput.pressed("restart") then
		self.board:restart()
		self:newGame()
	end
end
-- [flow]

-- [signals]
-- The board fires these from its fixedTick, on the main thread, between fixed
-- steps. No tick runs at the same time, so they can change anything.

-- one piece locked; it was soft dropped `soft` rows and hard dropped `hard` rows
function M:onLocked(soft, hard)
	self.score = self.score + soft + 2 * hard
	self:showStats()
end

-- `count` rows were full (1 to 4)
function M:onLines(count)
	self.score = self.score + line_points[count] * self.level
	self.lines = self.lines + count
	local level = self.start_level + self.lines // 10
	if level ~= self.level then
		self.level = level
		self.board.gravity = gravityFor(level)
		print(string.format("Level %d: %.1f rows a second", level, self.board.gravity))
	end
	self:showStats()
end

function M:onGameOver()
	self.state = "over"
	print(string.format("Game over: %d points, %d lines, level %d. Enter to play again", self.score, self.lines, self.level))
end
-- [signals]

return M

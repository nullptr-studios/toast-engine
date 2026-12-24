-- Make a game: Tetris. The keyboard, on the Board node itself: binds the piece
-- controls in Mini Input and turns held keys into calls to the board's C++
-- methods, with the delayed auto-repeat every falling-block game has.
--
-- Don't name a function here move, rotate, softDrop, hardDrop or restart. A
-- call to a reflected method also runs script functions with the same name on
-- that node, so it would run twice.
local M = {}

-- [vars]
-- how long a sideways key is held before it starts repeating
---@unit "s"
---@range 0 1
M.repeat_delay = 0.17

-- time between repeats once it does
---@unit "s"
---@range 0.01 0.5
M.repeat_interval = 0.05

---@unit "rows/s"
---@range 1 60
M.soft_drop_speed = 20
-- [vars]

-- [controls]
-- action -> keys, for Mini Input. Arrows and WASD both work
local controls = {
	piece_left = { "left", "a" },
	piece_right = { "right", "d" },
	piece_down = { "down", "s" },
	rotate_cw = { "up", "x", "w" },
	rotate_ccw = { "z", "q" },
	hard_drop = { "space" },
}

local function bindControls()
	for action, keys in pairs(controls) do
		minput.unbind(action)    -- bind() adds to a list, so without this every Play adds another copy
		for _, key in ipairs(keys) do
			minput.bind(action, key)
		end
	end
end
-- [controls]

-- [begin]
function M:begin()
	self._direction = 0     -- the sideways key held last frame: -1, 0 or 1
	self._repeat = 0        -- seconds until that key repeats
	self._drop_timer = 0
	if self:playMode() == PlayMode.editor then
		return
	end
	bindControls()
end
-- [begin]

-- [tick]
function M:tick()
	local dt = Time.delta()

	-- Sideways, with auto-repeat: one step the moment the key goes down, then nothing for
	-- repeat_delay, then a step every repeat_interval. Tapping moves one column, holding
	-- slides to the wall, and pressing the other way starts over at once
	local direction = minput.axis("piece_left", "piece_right")
	if direction ~= 0 and direction ~= self._direction then
		self:move(direction)
		self._repeat = self.repeat_delay
	elseif direction ~= 0 then
		self._repeat = self._repeat - dt
		while self._repeat <= 0 do
			self:move(direction)
			self._repeat = self._repeat + self.repeat_interval
		end
	end
	self._direction = direction

	-- soft drop: a row at a time, at its own speed, while the key is held
	if minput.down("piece_down") then
		self._drop_timer = self._drop_timer - dt
		while self._drop_timer <= 0 do
			self:softDrop()
			self._drop_timer = self._drop_timer + 1 / self.soft_drop_speed
		end
	else
		self._drop_timer = 0
	end

	-- turns and hard drops never repeat: one per press
	if minput.pressed("rotate_cw") then
		self:rotate(1)
	end
	if minput.pressed("rotate_ccw") then
		self:rotate(-1)
	end
	if minput.pressed("hard_drop") then
		self:hardDrop()
	end
end
-- [tick]

return M

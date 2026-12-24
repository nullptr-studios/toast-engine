-- Make a game: Pong. The rules. Lives on the court's root node: binds the
-- controls, serves, counts the points the ball reports through its `scored`
-- signal, lights the score pips, and starts a new match when someone presses
-- space after a win.
local M = {}

-- [vars]
M.ball = pong.Ball

---@range 1 21
M.points_to_win = 5

---@unit "s"
---@range 0 5
M.serve_delay = 1.0

-- read-only: you watch these in the inspector while playing, nobody edits them
---@readonly
M.left_score = 0

---@readonly
M.right_score = 0

-- waiting: not started (edit mode, or no ball to play with)
---@readonly
---@enum waiting serving playing over
M.state = "waiting"
-- [vars]

-- [controls]
-- action name -> key, for Mini Input
local controls = {
	left_up = "w",
	left_down = "s",
	right_up = "up",
	right_down = "down",
	restart = "space",
}

local function bindControls()
	for action, key in pairs(controls) do
		minput.unbind(action)    -- bind() adds to a list, so without this every Play adds another copy
		minput.bind(action, key)
	end
end
-- [controls]

-- [pips]
local lit = vec4(0.95, 0.95, 0.9, 1)
local dark = vec4(0.18, 0.18, 0.22, 1)

-- the pips of a row, in the order they sit in the hierarchy
local function pipsIn(self, row_name)
	local pips = self:search(row_name .. "/Pip")
	if #pips == 0 then
		warn(self:name() .. ": no " .. row_name .. "/Pip nodes, the score won't show")
	end
	return pips
end

-- lights the first `count` pips; with `blink`, the lit ones flash four times a second
local function showRow(pips, count, blink)
	local flash_on = math.floor(Time.uptime() * 4) % 2 == 0
	for i, pip in ipairs(pips) do
		local on = i <= count and (flash_on or not blink)
		pip.color = on and lit or dark
	end
end

function M:showScore()
	local over = self.state == "over"
	showRow(self._left_pips, self.left_score, over and self._winner == 1)
	showRow(self._right_pips, self.right_score, over and self._winner == 2)
end
-- [pips]

local function assigned(value)
	return value ~= nil and not tostring(value):find("^%a+Type%(")
end

-- [begin]
function M:begin()
	-- looking nodes up is harmless, so it happens in every mode
	self._left_pips = pipsIn(self, "LeftScore")
	self._right_pips = pipsIn(self, "RightScore")

	-- begin also runs while you're only editing the level. Binding keys, connecting
	-- to the ball and recoloring pips would happen to the scene you're editing (and
	-- the colors would end up saved in it), so all of that waits for a real game.
	if self:playMode() == PlayMode.editor then
		return
	end

	if not assigned(self.ball) then
		warn(self:name() .. ": no Ball set, nothing to play with")
		return
	end
	bindControls()
	self.ball.scored:connect(self, "onScored")
	self:newMatch()
end
-- [begin]

-- [flow]
function M:newMatch()
	self.left_score = 0
	self.right_score = 0
	self._winner = 0
	self:serveAfterDelay(math.random(2) == 1 and -1 or 1)
	self:showScore()
end

function M:serveAfterDelay(direction)
	self.state = "serving"
	self._serve_direction = direction
	self._timer = self.serve_delay
end

function M:tick()
	if self.state == "serving" then
		self._timer = self._timer - Time.delta()
		if self._timer <= 0 then
			self.ball:serve(self._serve_direction)
			self.state = "playing"
		end
	elseif self.state == "over" then
		self:showScore()    -- keeps the winner's row blinking
		if minput.pressed("restart") then
			self:newMatch()
		end
	end
end
-- [flow]

-- [scored]
-- connected to the ball's `scored` signal in begin; `player` is 1 (left) or 2 (right).
-- The ball fires it from its fixedTick, so this runs on the main thread between
-- fixed steps, never at the same time as our tick.
function M:onScored(player)
	if player == 1 then
		self.left_score = self.left_score + 1
	else
		self.right_score = self.right_score + 1
	end
	print(string.format("%d - %d", self.left_score, self.right_score))

	local best = math.max(self.left_score, self.right_score)
	if best >= self.points_to_win then
		self.state = "over"
		self._winner = player
		print((player == 1 and "Left" or "Right") .. " wins. Space to play again")
	else
		-- serve towards whoever just lost the point
		self:serveAfterDelay(player == 1 and 1 or -1)
	end
	self:showScore()
end
-- [scored]

return M

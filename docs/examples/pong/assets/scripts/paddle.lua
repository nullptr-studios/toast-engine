-- Make a game: Pong. Moves a paddle up and down: a person drives it with two
-- input actions, or, with `ai` ticked, it follows the ball by itself.
-- Attach it to a Cube that's a direct child of the court's root, so `position`
-- is a world position.
local M = {}

-- [vars]
---@name "Up action"
M.up_action = "left_up"

---@name "Down action"
M.down_action = "left_down"

---@unit "m/s"
---@range 0 40
M.speed = 11.0

-- how far the paddle's center may go from the middle; walls minus half a paddle
---@unit "m"
---@range 0 20
M.travel = 4.8

M.ai = false

---@name "Ball (AI only)"
M.ball = pong.Ball

-- the AI moves at this fraction of `speed`; below 1 it can be beaten
---@range 0 1
M.ai_skill = 0.75
-- [vars]

-- [ai]
-- a node slot nobody filled holds the type marker, not nil
local function assigned(value)
	return value ~= nil and not tostring(value):find("^%a+Type%(")
end

-- -1, 0 or 1 like minput.axis, with everything in between while it closes in
function M:aiDirection()
	local ball = self.ball
	if not assigned(ball) or not ball:exists() then
		return 0
	end
	-- follow the ball while it comes towards our side, drift back to the middle while it leaves
	local target = 0.0
	if ball.velocity.x * self.position.x > 0 then
		target = ball.position.z
	end
	-- full speed when far, slowing down inside half a meter; without that it
	-- overshoots the target every frame and shivers
	local gap = target - self.position.z
	return math.max(-1, math.min(1, gap / 0.5))
end
-- [ai]

-- [tick]
function M:tick()
	local direction, speed
	if self.ai then
		direction, speed = self:aiDirection(), self.speed * self.ai_skill
	else
		direction, speed = minput.axis(self.down_action, self.up_action), self.speed
	end

	local z = self.position.z + direction * speed * Time.delta()
	self.position.z = math.max(-self.travel, math.min(self.travel, z))
end
-- [tick]

return M

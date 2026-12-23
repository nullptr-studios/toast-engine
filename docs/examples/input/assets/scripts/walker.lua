-- Moves the node it's attached to: WASD to walk, left shift to run, space to jump.
-- Attach it to any Node3D standing at z = 0. It runs in the node's tick, on a worker
-- thread, and only reads minput, which nothing writes while nodes tick.

local M = {}

---@unit "m/s"
M.speed = 4.0
M.sprint_factor = 2.0
---@unit "m"
M.jump_height = 1.0

M._vertical = 0.0    -- leading underscore: private, not shown in the inspector

function M:tick()
	local dt = Time.delta()
	local x = minput.axis("move_left", "move_right")
	local y = minput.axis("move_back", "move_forward")

	local speed = self.speed
	if minput.down("sprint") then
		speed = speed * self.sprint_factor
	end

	local grounded = self.position.z <= 0.0
	if grounded and minput.pressed("jump") then
		self._vertical = math.sqrt(2.0 * 9.81 * self.jump_height)
	end
	self._vertical = self._vertical - 9.81 * dt

	self.position.x = self.position.x + x * speed * dt
	self.position.y = self.position.y + y * speed * dt
	self.position.z = math.max(0.0, self.position.z + self._vertical * dt)
	if self.position.z == 0.0 then
		self._vertical = 0.0
	end
end

return M

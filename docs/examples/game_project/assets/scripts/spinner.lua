-- Tutorial 1: the first script. Turns its node around the up axis (Z).
local M = {}

---@unit "°/s"
---@range -720 720
M.speed = 90.0

function M:tick()
	local step = quat.angleAxis(self.speed * Time.delta(), vec3(0, 0, 1))
	self.rotation = step * self.rotation
end

return M

-- Tutorial 5: listens to every sentry and logs when the player is seen and lost.
-- Put it on any node; connect each sentry's `spotted` and `lost` signals to it in the editor's signal panel.
local M = {}

---@readonly
M.watching = 0

function M:onSpotted(target)
	self.watching = self.watching + 1
	toast.warn(target:name() .. " was spotted (" .. self.watching .. " sentries chasing)")
end

function M:onLost()
	self.watching = math.max(0, self.watching - 1)
	if self.watching == 0 then
		toast.info("Every sentry gave up")
	end
end

return M

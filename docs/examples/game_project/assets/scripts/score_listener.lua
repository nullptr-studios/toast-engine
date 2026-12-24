-- Tutorial 6: logs the Score extension's events and pauses the game at the goal.
-- Needs the Score extension (docs/examples/extension) in the project's dependencies.
local M = {}

function M:init()
	-- init runs once per script instance, in the editor too; subscribing is harmless there
	self.listener:subscribe(Events.ScoreChanged, "onScoreChanged")
	self.listener:subscribe(Events.ScoreGoalReached, "onGoal")
end

function M:tick()
	-- side effects wait for the first frame of play, never in edit mode
	if not self._started then
		self._started = true
		Time.resume()
		score.reset()
	end
end

function M:onScoreChanged(e)
	toast.info("Score " .. e.total .. " (" .. e.reason .. ")")
	return false    -- don't consume it: other listeners still get it
end

function M:onGoal(e)
	toast.info("Goal of " .. e.goal .. " reached. Type 'reload' in the console (F12) to play again.")
	Time.pause()
	return false
end

return M

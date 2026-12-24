-- Tutorial 5: a sentry. Walks a route, spots the player inside its view cone,
-- chases it, gives up after a while and walks back to the route.
local M = {}

-- [vars]
---@name "Route"
M.route = Node3D       -- a node whose children are the waypoints, in order

---@name "Target"
M.target = Node3D      -- who to look out for, usually the player

---@unit "m/s"
---@range 0 20
M.walk_speed = 2.0

---@unit "m/s"
---@range 0 20
M.run_speed = 4.5

---@unit "s"
---@range 0 30
M.wait_time = 1.0

---@unit "s"
---@range 0 30
M.give_up_after = 3.0

-- a table of values becomes a group in the inspector
M.vision = {
	range = 8.0,
	cone = 60.0,     -- total angle in degrees
	debug = true,    -- draw the cone while playing
}

---@readonly
---@enum patrol chase return
M.mode = "patrol"

-- fired with the target when the sentry first sees it, and when it loses it
M.spotted = Signal.create("Node")
M.lost = Signal.create()
-- [vars]

-- [helpers]
-- node slots hold the type marker (Node3D) until someone fills them in
local function assigned(value)
	return value ~= nil and not tostring(value):find("^%a+Type%(")
end

local up = vec3(0, 0, 1)

-- a plain copy of a position (fields come back as live views of the node)
local function copy(v)
	return vec3(v.x, v.y, v.z)
end

-- moves self towards a point at a speed; returns true once it's there
local function walkTo(self, point, speed)
	local here = self.world_position
	local to = vec3(point.x - here.x, point.y - here.y, 0)    -- flat: sentries don't fly
	local distance = to:length()
	if distance < 0.05 then
		return true
	end
	local step = math.min(speed * Time.delta(), distance)
	local dir = to:normalize()
	self.world_position = self.world_position + dir * step
	-- Toast Engine is Z-up with +Y forward: turn around Z so +Y points along dir
	self.world_rotation = quat.angleAxis(math.deg(math.atan(-dir.x, dir.y)), up)
	return false
end

-- is the target inside the view cone?
local function sees(self, target)
	local to = target.world_position - self.world_position
	if to:length() > self.vision.range then
		return false
	end
	local forward = self.world_rotation * vec3(0, 1, 0)
	return math.deg(forward:angle(to)) <= self.vision.cone / 2
end

local function drawVision(self, color)
	local forward = self.world_rotation * vec3(0, 1, 0)
	Debug.drawCone(self.world_position, forward, self.vision.range, self.vision.cone / 2, color)
end
-- [helpers]

-- [states]
-- each state is a table of optional enter/tick/exit functions
local states = {}

states.patrol = {
	enter = function(self)
		self._wait = 0
	end,
	tick = function(self)
		if #self._points == 0 then
			return
		end
		if self._wait > 0 then
			self._wait = self._wait - Time.delta()
			return
		end
		if walkTo(self, self._points[self._next], self.walk_speed) then
			self._next = self._next % #self._points + 1
			self._wait = self.wait_time
		end
	end,
}

states.chase = {
	enter = function(self)
		self._unseen = 0
		self.spotted:fire(self._target)
	end,
	tick = function(self)
		if sees(self, self._target) then
			self._unseen = 0
		else
			self._unseen = self._unseen + Time.delta()
			if self._unseen >= self.give_up_after then
				self:go("return")
				return
			end
		end
		walkTo(self, copy(self._target.world_position), self.run_speed)
	end,
	exit = function(self)
		self.lost:fire()
	end,
}

states["return"] = {
	tick = function(self)
		if walkTo(self, self._points[self._next] or self._home, self.walk_speed) then
			self:go("patrol")
		end
	end,
}

function M:go(name)
	local old = states[self.mode]
	if old and old.exit then
		old.exit(self)
	end
	self.mode = name
	local new = states[name]
	if new.enter then
		new.enter(self)
	end
end
-- [states]

-- [lifecycle]
function M:init()
	-- we read the target's position in our tick; tick after it so we never
	-- read it while its own tick is writing it on another thread
	if assigned(self.target) then
		self:addDependsOn(self.target)
	end
end

function M:begin()
	self._home = copy(self.world_position)
	self._points = {}
	self._next = 1

	if assigned(self.route) then
		for _, point in ipairs(self.route:getChildren(Node3D)) do
			table.insert(self._points, copy(point.world_position))
		end
	end
	if #self._points == 0 then
		warn(self:name() .. ": the route is empty or not set, standing guard")
	end

	self._target = assigned(self.target) and self.target or nil
	self.mode = "patrol"
	states.patrol.enter(self)
end

function M:tick()
	local target = self._target
	if self.mode ~= "chase" and target and target:exists() and sees(self, target) then
		self:go("chase")
	end
	if self.mode == "chase" and not (target and target:exists()) then
		self:go("return")    -- the target was destroyed mid-chase
	end
	states[self.mode].tick(self)

	if self.vision.debug then
		drawVision(self, self.mode == "chase" and vec4(1, 0.2, 0.2, 1) or vec4(1, 1, 0.2, 1))
	end
end

-- in the editor, while not playing: show the cone so it's easy to place sentries
function M:editorTick()
	if self.vision.debug then
		drawVision(self, vec4(1, 1, 0.2, 1))
	end
end
-- [lifecycle]

return M

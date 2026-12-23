---@meta

--[[
 * @file toast.d.lua
 * @author Xein
 * @date 14 Jul 2026
 * @brief Globals every script gets: logging, defer, asset loading, Time, Debug drawing and Tracy zones.
 *
 * This file only describes the API for the language server. The functions are
 * registered in C++ by LuaState::registerApi (scripting/lua_state.cpp).
]]

--- Logs at info level on the "Lua" channel. Arguments are converted with
--- tostring and joined by tabs, the same as stock print, but the text goes to
--- the engine log instead of stdout.
---@param ... any
function print(...) end

--- Like print(), at warning level.
---@param ... any
function warn(...) end


--- Runs `fn` later on the main thread, after the current tick's work is done.
---
--- Use it for anything that changes the tree from a tick that runs in
--- parallel, like creating or destroying nodes. `fn` keeps its upvalues. It
--- must be a function from a script, so C functions are rejected.
---@param fn fun()
---@usage
--- defer(function() self:create(Node3D) end)
function defer(fn) end

--- Logging and asset loading. The log functions take a single string and write
--- to the "Lua" channel at the matching level.
---@class toastlib
toast = {}

---@param message string
function toast.trace(message) end

---@param message string
function toast.info(message) end

---@param message string
function toast.warn(message) end

---@param message string
function toast.error(message) end

--- Loads an asset by URI, or returns the one already loaded.
---
--- Check `hasValue()` on the result: a missing asset gives an empty handle,
--- not an error.
---@param uri string
---@return Asset
---@usage
--- local curve = toast.load("assets://curves/jump.tcurve")
function toast.load(uri) end

--- What node:playMode() returns.
---@enum PlayMode
PlayMode = {
	--- An editor tab in edit mode. load, init and begin run; the gameplay ticks don't
	editor = 0,
	--- The game is running: Play in the editor, the player, a shipped game
	play = 1,
	--- Simulate in the editor (Shift+F5): the game runs, but with the editor camera
	simulate = 2,
}

--- Frame timing. All values are in seconds.
Time = {}

--- Simulation delta of the current frame, scaled and clamped. 0 while paused.
--- This is the one to multiply speeds by.
---@return number
function Time.delta() end

--- Wall time of the last frame, ignoring scale, clamp and pause.
---@return number
function Time.rawDelta() end

--- Time between the last two rendered frames. 0 until the renderer has drawn twice.
---@return number
function Time.renderDelta() end

--- Simulation frame counter. The first tick makes it 1.
---@return integer
function Time.frame() end

--- Seconds since the engine started.
---@return number
function Time.uptime() end

--- Rendered frames per second, from the last render delta. 0 before the renderer ticks.
---@return number
function Time.fps() end

--- Simulation ticks per second, from the last delta. 0 while paused.
---@return number
function Time.tps() end

--- Gets the time scale, or sets it when called with a value (1 is normal
--- speed, 0 freezes game time without pausing). A new value applies from the
--- next tick. Editing the `time.scale` setting overwrites it.
---@param value number?
---@return number
function Time.scale(value) end

--- True while the simulation is paused.
---@return boolean
function Time.paused() end

--- Pauses the simulation: delta() returns 0 until resume().
function Time.pause() end

--- Resumes after pause().
function Time.resume() end

--- UI localization. The engine doesn't register this table itself. It comes
--- from the mafia-ui extension, so it is nil when that extension isn't loaded.
UI = {}

---@param language string
function UI.setLanguage(language) end

---@return string
function UI.language() end

--- Tracy profiler zones from Lua. When the engine is built without
--- TRACY_ENABLE these are no-ops, so they're safe to leave in.
---@usage
--- tracy.ZoneBeginN("pathfinding")
--- -- ...
--- tracy.ZoneEnd()
tracy = {}

function tracy.ZoneBegin() end

---@param name string
function tracy.ZoneBeginN(name) end

function tracy.ZoneEnd() end

---@param text string
function tracy.ZoneText(text) end

---@param text string
function tracy.Message(text) end

--- A value that names a node or asset type, for searchType(), getChildren(),
--- create() and friends. Every reflected node type and every asset type with a
--- Lua name gets a global marker (Node3D, Curve...). Engine namespaces are
--- dropped, extension namespaces become tables (physics.RigidBody).
---@class TypeMarker<T>

-- concrete markers come from the engine so their names stay in sync

---@type TypeMarker<Asset>
Asset = nil

--- Debug drawing. Shapes last one frame, so draw them every tick you want
--- them visible. They only show up when the active renderer supports debug
--- draw.
---
--- Colors default to white (frustums to yellow). `segments` is a hint for
--- round shapes; leave it out and the renderer picks.
---@class Debug
Debug = {}

---@param start vec3
---@param end_ vec3
---@param color? vec4
function Debug.drawLine(start, end_, color) end

---@param min vec3
---@param max vec3
---@param color? vec4
function Debug.drawBox(min, max, color) end

---@param center vec3
---@param radius number
---@param color? vec4
---@param segments? integer Subdivisions; the renderer's default when left out.
function Debug.drawSphere(center, radius, color, segments) end

---@param center vec3
---@param radius number
---@param color? vec4
function Debug.drawSolidSphere(center, radius, color) end

---@param world_position vec3
---@param size number
---@param texture Asset
---@param tint? vec4
function Debug.drawBillboard(world_position, size, texture, tint) end

---@param mesh Asset
---@param position vec3
---@param rotation? quat identity when left out
---@param scale? vec3 default vec3(1, 1, 1)
---@param tint? vec4
function Debug.drawMesh(mesh, position, rotation, scale, tint) end

--- Text at a point in the world. Renderers may ignore it: mafia-voxels draws nothing yet.
---@param position vec3
---@param text string
---@param color? vec4
function Debug.drawText(position, text, color) end

---@param from vec3
---@param to vec3
---@param color? vec4
---@param head_size? number default 0.2
function Debug.drawArrow(from, to, color, head_size) end

---@param apex vec3
---@param direction vec3
---@param length number
---@param half_angle_degrees number
---@param color? vec4
---@param segments? integer Subdivisions; the renderer's default when left out.
function Debug.drawCone(apex, direction, length, half_angle_degrees, color, segments) end

--- Draws what a perspective camera at `position`, facing `rotation`, sees.
--- The camera looks along its local +Y with +Z up, like every node.
---
---     local cam = self:find("Camera")
---     Debug.drawFrustum(cam.world_position, cam.world_rotation, 70, 16 / 9, 0.1, 30)
---@param position vec3
---@param rotation quat
---@param fov_degrees number vertical field of view
---@param aspect number width / height
---@param near number
---@param far number
---@param color? vec4 default yellow
function Debug.drawFrustum(position, rotation, fov_degrees, aspect, near, far, color) end

--- A box that can be rotated, unlike drawBox. `size` is the full width,
--- depth and height along the box's own axes.
---@param center vec3
---@param size vec3
---@param rotation? quat identity when left out
---@param color? vec4
---@param fill? boolean
function Debug.drawShapeBox(center, size, rotation, color, fill) end

--- A capsule whose straight part runs along its local Y axis.
---@param center vec3
---@param radius number
---@param height number length of the straight part, without the caps
---@param rotation? quat identity when left out
---@param color? vec4
---@param fill? boolean
function Debug.drawCapsule(center, radius, height, rotation, color, fill) end

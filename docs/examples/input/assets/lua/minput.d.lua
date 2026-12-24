---@meta
--[[
 * @file minput.d.lua
 * @brief Autocomplete for the Mini Input functions. The editor copies this into the project's .toast/lua.
]]

---Named actions over keyboard and mouse.
---@class minput
minput = {}

---True while any control bound to the action is held.
---@param action string
---@return boolean
function minput.down(action) end

---True on the frame the action went down.
---@param action string
---@return boolean
function minput.pressed(action) end

---True on the frame the action went up.
---@param action string
---@return boolean
function minput.released(action) end

---`down(positive) - down(negative)`: -1, 0 or 1.
---@param negative string
---@param positive string
---@return number
function minput.axis(negative, positive) end

---Adds a control ("space", "w", "left", "lshift", "mouse1"...) to an action. Errors on a name it doesn't know.
---@param action string
---@param control string
function minput.bind(action, control) end

---Removes every control from an action.
---@param action string
function minput.unbind(action) end

---@meta

--[[
 * @file node.d.lua
 * @author Xein
 * @date 14 Jul 2026
 * @brief The Node handle scripts use to reach the tree, plus the Asset and Curve handles.
 *
 * A script is a module table. Its functions run as methods on the node it's
 * attached to, so `self` is that node and its reflected fields (position...)
 * read and write straight through to C++. A minimal script:
]]

--   local M = {}
--   M.speed = 4.0
--   function M:tick()
--       self.position = self.position + vec3(0, 0, self.speed * Time.delta())
--   end
--
--   return M

--- A handle to a node. It doesn't keep the node alive: when the node is
--- destroyed the handle goes dead, exists() returns false, and most methods
--- raise "node reference is dead". Hold on to handles across frames, but
--- check exists() first.
---
--- Reflected fields and methods of the node's C++ type are reachable as
--- `node.field` (an `m_` prefix is optional) and `node:method()`. The built-in methods below always win
--- over a field with the same name.
---
--- A script's `self` is accepted anywhere a Node is: signal arguments, node
--- fields (`door.opener = self`), method arguments, node lists. The one place
--- it isn't is `==`: Lua never compares a table with a handle, and two
--- handles to the same node aren't `==` either. Compare `a:uid() == b:uid()`.
---@class Node
---@field listener EventListener
local NodeProxy = {}

---@return boolean
function NodeProxy:exists() end

---@return string [Display name. Siblings may share one - this is not an identifier]
function NodeProxy:name() end

---@return integer [Stable unique identifier, assigned at construction or deserialization. Never changes]
function NodeProxy:uid() end

--- Whether this node's tree is being edited, played or simulated. The editor
--- runs load, init and begin on a level while you're only editing it, so
--- anything that should only happen in a running game checks this first.
--- The answer never changes for a node: the play copy of a level is a
--- separate tree.
---@return PlayMode
---@usage
--- function M:begin()
---     if self:playMode() == PlayMode.editor then return end
---     self:spawnWave()
--- end
function NodeProxy:playMode() end

--- Finds a node by path. `"Arm/Hand"` starts at this node, `"root/..."` at the
--- top of this node's tree, `"world/..."` at the world root and
--- `"global/..."` in the global trees. It walks the subtree on every call, so
--- look nodes up once (in begin) and keep the handle.
---@param query string
---@return Node? [The first match, or an empty box if nothing was found]
function NodeProxy:find(query) end

--- Like find(), but returns every match.
---@param query string
---@return Node[] [All matches in depth-first order; may be empty]
function NodeProxy:search(query) end

---@return Node? [nil for a root node]
function NodeProxy:parent() end

--- The top of this node's tree.
---@return Node
function NodeProxy:root() end

--- Every node of a type in this subtree, derived types included. A string can
--- be the full C++ name or just the last part ("Node3D").
---@generic T : Node
---@param type TypeMarker<T>|string
---@return T[] [All matches in depth-first order]
function NodeProxy:searchType(type) end

---@generic T : Node
--- Direct children, optionally only those of a type. The list is a snapshot:
--- children added or removed later don't change it.
---@param type? TypeMarker<T>|string
---@return T[]
function NodeProxy:getChildren(type) end

---@generic T : Node
---@param type? TypeMarker<T>|string
--- Creates a child of the given type. Changing the tree from a tick that runs
--- in parallel isn't safe, so wrap the call in defer() there.
---@return T? [The new child node, or an empty box if the type is not registered]
function NodeProxy:create(type) end

--- Makes this node tick after `other` in the same frame. Use it when this
--- node reads something `other` writes during its tick. Call it from init(),
--- because the schedule only picks the edge up when the tree changes.
--- probably shouldnt use in lua - dante
---@param other Node
function NodeProxy:addDependsOn(other) end

--- Says this node calls into `other`'s Lua (its script functions or
--- variables) during ticks. Both nodes then run on one interpreter, so the
--- calls are safe. Unlike addDependsOn() it doesn't order them. It takes
--- effect on the next frame.
---@param other Node
function NodeProxy:interactsWith(other) end

--- Calls a method by name: a reflected C++ method or a script function.
---@param method string [Name of the function]
---@param ... any [Arguments forwarded to the function parameters]
---@return any [R Return type, for non-void the most-derived C++ return value is returned]
function NodeProxy:call(method, ...) end

--- Gets the enabled flag, or sets it when called with a value. A disabled
--- node and its children don't tick. Setting it while a parent is disabled
--- does nothing at all, so the node comes back enabled with its parent.
---@param value boolean?
---@return boolean?
function NodeProxy:enabled(value) end

--- A handle to a loaded asset, as returned by toast.load(). Reflected asset
--- fields can be read as `asset.field`.
---@class Asset
local AssetProxy = {}

---@return string
function AssetProxy:path() end

---@return integer
function AssetProxy:uid() end

--- False when the asset couldn't be found or loaded.
---@return boolean
function AssetProxy:hasValue() end

---@return string
function AssetProxy:type() end

--- A curve asset. eval() returns a number, vec2 or vec3 depending on
--- dimension(). The typed variants skip that check when you already know.
---@class Curve : Asset
local CurveProxy = {}

---@param t number
---@return number|vec2|vec3
function CurveProxy:eval(t) end

---@param t number
---@return number
function CurveProxy:eval1D(t) end

---@param t number
---@return vec2
function CurveProxy:eval2D(t) end

---@param t number
---@return vec3
function CurveProxy:eval3D(t) end

---@return integer
function CurveProxy:dimension() end

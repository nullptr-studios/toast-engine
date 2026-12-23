-- ============================================================
-- AUTO-GENERATED FILE - DO NOT MODIFY DIRECTLY
-- Changes will not persist
-- ============================================================

---@class Node
---@field parent Node
---@field source_prefab Prefab
---@field scripts Script[]
---@field on_enable Signal1<Node>
---@field on_disable Signal1<Node>
---@field on_begin Signal1<Node>
---@field on_end Signal1<Node>

---@type TypeMarker<Node>
Node = nil

---@class Node3D : Node
---@field position vec3
---@field rotation quat
---@field scale vec3
---@field world_position vec3
---@field world_rotation quat
---@field world_scale vec3

---@type TypeMarker<Node3D>
Node3D = nil

---@class Volume : Node3D
---@field debug_color color4
---@field debug_fill boolean
---@field is_global boolean
---@field priority integer
---@field weight number
---@field blend_distance number
---@field node_exited Signal1<Node>
---@field node_entered Signal1<Node>

---@type TypeMarker<Volume>
Volume = nil


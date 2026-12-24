---@meta
-- Hand-written stubs for the methods palettes_extension.cpp adds to palette assets.
-- The editor copies this file into the project's .toast/lua/ folder.

---@class Palette : Asset
local Palette = {}

---Number of colors in the palette.
---@return integer
function Palette:count() end

---One color, 1-based. Indices past the end wrap around.
---@param index integer
---@return vec4
function Palette:color(index) end

---The extension's Lua table, filled in palettes_extension.cpp.
palettes = {}

---The extension's bundled palette, core://Palettes/palettes/sweetie.cpal
---@type string
palettes.sweetie = ""

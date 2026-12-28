--[[
 * @file xmake.lua
 * @brief Tutorial 9c: the software renderer extension.
]]

set_project("renderer-software")
set_xmakever("3.0.0")
add_rules("mode.debug", "mode.releasedbg", "mode.release")

includes(path.join(os.getenv("TOAST_SDK"), "xmake"))

target("renderer_software", function()
	add_rules("toast.extension")
	add_files("src/**.cpp")
end)

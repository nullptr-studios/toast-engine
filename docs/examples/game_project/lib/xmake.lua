--[[
 * @file xmake.lua
 * @author Xein
 * @date 09 Dec 2026
]]

set_project("game")
set_xmakever("3.0.0")
add_rules("mode.debug", "mode.releasedbg", "mode.release")

includes(path.join(os.getenv("TOAST_SDK"), "xmake"))

-- add_requires("stb")

target("game", function()
	add_rules("toast.extension")
	add_files("src/**.cpp")
	-- add_packages("stb")

	-- set_values("toast.bin_files", "external/bin/*.dll")
end)

--[[
 * @file xmake.lua
 * @brief Tutorial 9: the OpenGL renderer extension.
]]

set_project("renderer-opengl")
set_xmakever("3.0.0")
add_rules("mode.debug", "mode.releasedbg", "mode.release")

includes(path.join(os.getenv("TOAST_SDK"), "xmake"))

-- our own copy of SDL: the engine links SDL statically and doesn't export it
add_requires("libsdl3")

target("renderer_opengl", function()
	add_rules("toast.extension")
	add_files("src/**.cpp")
	add_packages("libsdl3")
end)

--[[
 * @file xmake.lua
 * @brief Tutorial 9: the OpenGL renderer extension.
]]

set_project("renderer-opengl")
set_xmakever("3.0.0")
add_rules("mode.debug", "mode.releasedbg", "mode.release")

includes(path.join(os.getenv("TOAST_SDK"), "xmake"))

-- GL/glcorearb.h, and the KHR/khrplatform.h it includes
add_requires("opengl-headers", "egl-headers")

target("renderer_opengl", function()
	add_rules("toast.extension")
	add_files("src/**.cpp")
	add_packages("opengl-headers", "egl-headers")
end)

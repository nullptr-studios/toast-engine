--[[
 * @file xmake.lua
 * @brief Tutorial 9a: the Vulkan renderer extension.
]]

set_project("renderer-vulkan")
set_xmakever("3.0.0")
add_rules("mode.debug", "mode.releasedbg", "mode.release")

includes(path.join(os.getenv("TOAST_SDK"), "xmake"))

-- headers, and the loader that finds the driver at runtime; no SDL here, the engine's window is enough
add_requires("vulkan-headers", "vulkan-loader")

target("renderer_vulkan", function()
	add_rules("toast.extension")
	add_files("src/**.cpp")
	add_packages("vulkan-headers", "vulkan-loader")
end)

--[[
 * @file xmake.lua
 * @brief Tutorial 9b: the Direct3D 12 renderer extension (Windows only).
]]

set_project("renderer-dx12")
set_xmakever("3.0.0")
add_rules("mode.debug", "mode.releasedbg", "mode.release")

includes(path.join(os.getenv("TOAST_SDK"), "xmake"))

-- our own SDL, for a window whose HWND we can hand to DXGI
add_requires("libsdl3")

target("renderer_dx12", function()
	set_enabled(is_plat("windows"))
	add_rules("toast.extension")
	add_files("src/**.cpp")
	add_packages("libsdl3")
	-- Direct3D 12, DXGI, and the HLSL compiler all ship with the Windows SDK
	add_syslinks("d3d12", "dxgi", "d3dcompiler")
end)

--[[
 * @file xmake.lua
 * @brief Tutorial 10: the OpenGL renderer with editor viewport support.
 *
 * The editor part needs the editor SDK's headers. toast_editor_include()
 * finds them through TOAST_EDITOR_SDK, which the editor sets when it starts.
 * Without them the extension still builds; it just can't show anything in the editor.
]]

set_project("renderer-editor")
set_xmakever("3.0.0")
add_rules("mode.debug", "mode.releasedbg", "mode.release")

includes(path.join(os.getenv("TOAST_SDK"), "xmake"))

option("editor", { default = true, showmenu = true, description = "Build the editor viewport when the editor SDK is found" })

--! [find_editor]
-- toast_editor_include() comes with the SDK's xmake helpers. It's the editor SDK's include
-- folder (the editor exports TOAST_EDITOR_SDK when it starts), or nil when there's no editor.
local editor_include = has_config("editor") and toast_editor_include() or nil
--! [find_editor]

-- GL/glcorearb.h, and the KHR/khrplatform.h it includes
add_requires("opengl-headers", "egl-headers")

target("renderer_editor", function()
	add_rules("toast.extension")
	add_files("src/**.cpp")
	add_packages("opengl-headers", "egl-headers")
	if editor_include then
		-- headers only: IViewport is an interface, so there's no editor library to link
		add_includedirs(editor_include)
		add_defines("EDR_HAS_EDITOR=1")
	else
		add_defines("EDR_HAS_EDITOR=0")
	end
end)

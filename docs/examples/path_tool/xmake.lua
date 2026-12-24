--[[
 * @file xmake.lua
 * @brief The PathPointsTool example from the gizmos manual page.
 *
 * The tool needs the editor SDK's headers. toast_editor_include() finds them
 * through TOAST_EDITOR_SDK, which the editor sets when it starts. Without them
 * the extension still builds, with the Path node and no tool.
]]

set_project("paths")
set_xmakever("3.0.0")
add_rules("mode.debug", "mode.releasedbg", "mode.release")

includes(path.join(os.getenv("TOAST_SDK"), "xmake"))

local editor_include = toast_editor_include()

target("paths", function()
	add_rules("toast.extension")
	add_files("src/**.cpp")
	if editor_include then
		add_includedirs(editor_include)
		add_defines("PATHS_HAS_EDITOR=1")
	else
		add_defines("PATHS_HAS_EDITOR=0")
	end
end)

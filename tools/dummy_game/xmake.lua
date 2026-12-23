--[[
 * @file xmake.lua
 * @author Xein
 * @date 28 Nov 2026
 * @brief A tiny game extension used to test the engine, builds in-tree or on its own against TOAST_SDK
]]

local standalone = os.scriptdir() == os.projectdir()
if standalone then
	set_project("dummy_game")
	add_rules("mode.debug", "mode.releasedbg", "mode.release")
	includes(path.join(os.getenv("TOAST_SDK") or "", "xmake", "rules"))
end

target("dummy_game", function()
	add_rules("toast.extension")
	add_files("src/**.cpp")
	set_group("tools")
	if not standalone then
		set_default(false)
		add_deps("toast-engine", "reflection_generator")
	end
end)

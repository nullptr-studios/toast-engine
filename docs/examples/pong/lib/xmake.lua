--[[
 * @file xmake.lua
 * @brief Make a game: Pong. The game's own C++, one node type (pong::Ball).
 *
 * The manifest is pong.toast, one folder up. Its `dependencies` (the tutorial
 * renderer and Mini Input) are built and linked by the toast.extension rule,
 * so nothing here mentions them.
]]

set_project("pong")
set_xmakever("3.0.0")
add_rules("mode.debug", "mode.releasedbg", "mode.release")

includes(path.join(os.getenv("TOAST_SDK"), "xmake"))

target("pong", function()
	add_rules("toast.extension")
	add_files("src/**.cpp")
end)

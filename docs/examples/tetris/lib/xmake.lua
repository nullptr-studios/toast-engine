--[[
 * @file xmake.lua
 * @brief Make a game: Tetris. The game's own C++, one node type (tetris::Board).
 *
 * The manifest is tetris.toast, one folder up. Its `dependencies` (the tutorial
 * renderer and Mini Input) are built and linked by the toast.extension rule,
 * so nothing here mentions them.
]]

set_project("tetris")
set_xmakever("3.0.0")
add_rules("mode.debug", "mode.releasedbg", "mode.release")

includes(path.join(os.getenv("TOAST_SDK"), "xmake"))

target("tetris", function()
	add_rules("toast.extension")
	add_files("src/**.cpp")
end)

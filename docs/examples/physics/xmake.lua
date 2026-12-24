set_project("docs-physics")
set_xmakever("3.0.0")
add_rules("mode.debug", "mode.releasedbg", "mode.release")

includes(path.join(os.getenv("TOAST_SDK"), "xmake"))

target("minphys", function()
	add_rules("toast.extension")
	add_files("src/**.cpp")
end)

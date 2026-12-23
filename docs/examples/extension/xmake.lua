-- Tutorial 6: an extension with a service, events, settings and a console command.
set_project("score")
set_xmakever("3.0.0")
add_rules("mode.debug", "mode.releasedbg", "mode.release")

includes(path.join(os.getenv("TOAST_SDK"), "xmake"))

target("score", function()
	add_rules("toast.extension")
	add_files("src/**.cpp")
end)

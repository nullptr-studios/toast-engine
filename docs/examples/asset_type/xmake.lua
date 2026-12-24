-- Tutorial 3: a new asset type. Builds against the SDK in TOAST_SDK.
set_project("palettes")
set_xmakever("3.0.0")
add_rules("mode.debug", "mode.releasedbg", "mode.release")

includes(path.join(os.getenv("TOAST_SDK"), "xmake"))

target("palettes", function()
	add_rules("toast.extension")
	add_files("src/**.cpp")
end)

--[[
 * @file xmake.lua
 * @author Xein
 * @date 10 Dec 2026
 * @brief Small C# launcher that runs a packed game
]]

target("player", function ()
	set_kind("binary")
	set_group("tools")
	add_rules("csharp")
	set_toolchains("dotnet") -- --toolchain=gcc and the like replace the default ones, and they have no C# compiler
	add_files("src/*.cs")
	add_deps("toast-engine", { inherit = false }) -- loaded throug p/invoxe so dont link
	set_symbols("none")

	set_values("csharp.target_framework", "net8.0")
	set_values("csharp.root_namespace", "Toast.Player")
	set_values("csharp.allow_unsafe_blocks", "true")
	set_values("csharp.satellite_resource_languages", "en")

	if is_mode("debug", "releasedbg") then
		set_values("csharp.properties", "DefineConstants=TOAST_DEBUGGER")
	end

	-- one executable with the .NET runtime inside
	set_values("csharp.self_contained", "true")
	set_values("csharp.publish_single_file", "true")
	set_values("csharp.include_native_libraries_for_self_extract", "true")
	if is_plat("windows") then
		set_values("csharp.runtime_identifier", "win-x64")
		-- no console window
		add_values("csharp.properties", "DebugType=none", "OutputType=WinExe")
	else
		set_values("csharp.runtime_identifier", is_plat("macosx") and "osx-arm64" or "linux-x64")
		add_values("csharp.properties", "DebugType=none")
	end

	-- the rule only publishes on install, a plain build ignores PublishSingleFile
	-- the editor ships games from the build folder, so publish there too and keep the loose files out of it
	on_load( function (target)
		local loose = path.absolute(path.join(target:autogendir(), "bin"))
		target:add("csflags", "-t:Publish",
			"-p:PublishDir=" .. path.absolute(target:targetdir()),
			"-p:OutDir=" .. loose, { force = true, expand = false })
		if target:is_plat("windows") then
			target:add("csflags", "-p:ApplicationIcon=" .. path.join(os.projectdir(), "icons", "ico", "player.ico"),
				{ force = true, expand = false })
		end
	end)
end)

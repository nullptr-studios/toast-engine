--[[
 * @file xmake.lua
 * @author Xein
 * @date 10 Dec 2026
 * @brief Publishes the C# reflection generator as a single executable through dotnet
]]

target("reflection_generator", function()
	set_kind("binary")
	set_group("tools")
	set_default(false)
	-- reflection runs the exe in before_build so it must exist by then
	set_policy("build.fence", true)

	-- one file: libraries, templates and the tree-sitter natives (runtime + C++ grammar) are inside reflection_generator(.exe);
	on_build(function(target)
		import("lib.detect.find_tool")
		import("core.project.config")

		local dotnet = assert(find_tool("dotnet"), "dotnet was not found, it is needed to build the reflection generator")
		local rid = is_host("windows") and "win-x64" or (is_host("macosx") and (os.arch() == "arm64" and "osx-arm64" or "osx-x64") or "linux-x64")
		local configuration = config.get("mode") == "debug" and "Debug" or "Release"
		local obj = path.absolute(path.join(target:autogendir(), "obj")) .. (is_host("windows") and "\\" or "/")
		os.mkdir(target:targetdir())
		os.vrunv(dotnet.program, {
			"publish", path.join(os.scriptdir(), "reflection_generator.csproj"),
			"-c", configuration, "-r", rid, "--self-contained", "false",
			"-p:BaseIntermediateOutputPath=" .. obj,
			"-p:BaseOutputPath=" .. path.absolute(path.join(target:autogendir(), "bin")) .. (is_host("windows") and "\\" or "/"),
			"-o", path.absolute(target:targetdir()), "--nologo", "-v", "q",
		})
	end)

	on_install(function(target)
		local out = path.join(target:installdir(), "tools", "reflection_generator")
		os.mkdir(out)
		os.cp(target:targetfile(), out)
	end)
end)

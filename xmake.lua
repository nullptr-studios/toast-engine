--[[
 * @file xmake.lua
 * @author Xein
 * @date 11 Dec 2026
 *
 * `xmake` builds everything an SDK ships: the engine, the player and the tools
 * `xmake build -a` adds the self-tests and the dummy game
 *
 * `xmake install -o <dir> toast-engine` produces an SDK, and `xmake build layout` prepares the build
 * folder out like one so it can be used as TOAST_SDK directly
]]

set_project("toast-engine")
local version = os.getenv("TOAST_VERSION") or "3.0.0"
set_version(version)
add_defines("TOAST_VERSION=\"" .. version .. "\"")
set_xmakever("3.0.8")

add_rules("mode.debug", "mode.releasedbg", "mode.release")

set_policy("package.include_external_headers", true)
set_languages("cxx23")
set_warnings("allextra")
set_encodings("utf-8")

if is_plat("windows") then
	set_runtimes("MD")
	add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN", "_CRT_SECURE_NO_WARNINGS")
	-- c4324 padding is on purpose from math type alignment
	-- reflection attributes are read by the generator not the compiler
	add_cxflags("/wd4251", "/wd4275", "/wd4324", "/wd4702", "/wd5030", "/wd5222", { tools = { "cl", "clang_cl" } })
else
	add_cxflags("-Wno-attributes")
end

-- generate compile commands
add_rules("plugin.compile_commands.autoupdate", { outputdir = "." })

includes("xmake/rules")

add_rules("toast.format", "toast.symbols")

includes("engine")
includes("player")
includes("tools")
includes("docs/xmake")
includes("xmake/scripts/tidy.lua")

-- "layout" copies headers, third-party includes, the xmake rules, assets and
-- protos into the engine's build folder
-- After it runs, the build folder has the same shape as an installed SDK,
-- which is how the editor and extensions can point TOAST_SDK at a fresh build
-- without installing anything
target("layout", function ()
	set_kind("phony")
	add_deps("toast-engine")

	on_build( function (target)
		import("core.project.project")

		local engine = project.target("toast-engine")
		local out = engine:targetdir()
		local root = os.projectdir()
		local function copy(from, to)
			os.mkdir(to)
			os.cp(from, to .. "/")
		end

		-- include/
		local include = path.join(out, "include")
		copy(path.join(root, "engine", "include", "*"), include)
		copy(path.join(root, "engine", "src", "toast", "ffi"), path.join(include, "toast"))
		for _, name in ipairs({ "glm", "tracy", "toml++", "nlohmann_json" }) do
			local pkg = engine:pkg(name)
			if pkg then
				for _, dir in ipairs(table.wrap(pkg:get("sysincludedirs") or pkg:get("includedirs"))) do
					copy(path.join(dir, "*"), include)
				end
			end
		end

		-- xmake/scripts is for working on the engine
		copy(path.join(root, "xmake", "*|scripts"), path.join(out, "xmake"))

		-- Tracy's defines and import library
		local tracy = engine:pkg("tracy")
		if tracy then
			io.writefile(path.join(out, "xmake", "tracy_defines.txt"), table.concat(table.wrap(tracy:get("defines")), "\n"))
			for _, dir in ipairs(table.wrap(tracy:get("linkdirs"))) do
				for _, lib in ipairs(os.files(path.join(dir, "*.lib"))) do
					copy(lib, path.join(out, "lib"))
				end
			end
		end

		-- assets/ and protos/
		copy(path.join(root, "engine", "assets", "*"), path.join(out, "assets"))
		copy(path.join(root, "protos", "*.proto"), path.join(out, "protos"))
	end)
end)

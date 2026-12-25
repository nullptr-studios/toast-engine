--[[
 * @file reflect.lua
 * @author Xein
 * @date 27 Nov 2026
 * @brief The toast.reflect rule: runs the reflection generator before each build
]]

-- toast.extension sets the module id after this rule loads
local function _paths(target)
	local root = path.join(target:targetdir(), "reflect", target:name())
	return {
		root = root,
		generated = path.join(target:targetdir(), "include", "generated", target:name()),
		database = path.join(root, "reflect.json"),
		lua_stubs = path.join(root, "types.d.lua"),
		event_stubs = path.join(root, "events.d.lua"),
	}
end

--- Runs the reflection generator over a module's sources before it compiles
---
--- The generator reads the C++ headers, finds the reflected types and writes
--- four things into build/<plat>/<arch>/<mode>/:
--- include/generated/<target>/reflect.generated.cpp (the registration
--- function, compiled into the module), reflect/<target>/reflect.json (the
--- type database the editor reads), and types.d.lua plus events.d.lua (Lua
--- stubs for the language server).
---
--- The generator comes from the reflection_generator target when it's part of
--- the same project (engine builds). Otherwise it's looked up in the SDK:
--- TOAST_SDK first, then --toast_sdk. TOAST_SDK wins because the editor sets it
--- when it builds a project, and a stale cached config shouldn't override that.
---@value toast.module string Module name written into the database, default the target name
---@value toast.namespace string C++ namespace of the generated code, default "toast"
---@value toast.register_fn string Name of the generated registration function, default "registerModuleTypes"
---@value toast.reflect_input string[] Folders to scan, relative to the xmake.lua; default "src"
---@value toast.lua_sources boolean Link the Lua stubs to the headers by absolute path. Only for stubs that stay on the machine that built them, default off
---@value toast.reflect_root string Include root for the generated #include lines, default "src"
rule("toast.reflect")
	on_load(function(target)
		local paths = _paths(target)
		os.mkdir(paths.generated)

		-- generator rewrites the registration file before the build
		local registration = path.join(paths.generated, "reflect.generated.cpp")
		if not os.isfile(registration) then
			io.writefile(registration, "// generated before the build\n")
		end
		target:add("files", registration)
		target:add("includedirs", paths.generated)
		target:data_set("toast.reflect.paths", paths)
	end)

	before_build(function(target)
		import("core.base.option")
		import("core.project.config")

		local paths = target:data("toast.reflect.paths")
		local module = target:values("toast.module") or target:name()

		local generator
		local dep = target:dep("reflection_generator")
		if dep then
			generator = dep:targetfile()
		else
			-- editor TOAST_SDK wins over a cached --toast_sdk
		local sdk = os.getenv("TOAST_SDK")
		if not sdk or #sdk == 0 then
			sdk = config.get("toast_sdk")
		end
			if not sdk or #sdk == 0 then
				raise("%s: set --toast_sdk=<engine sdk> (or TOAST_SDK) to find the reflection generator", target:name())
			end
			local exe = "reflection_generator" .. (is_host("windows") and ".exe" or "")
			generator = path.join(sdk, exe)
			if not os.isfile(generator) then
				generator = path.join(sdk, "tools", "reflection_generator", exe)
			end
		end
		if not os.isfile(generator) then
			raise("reflection generator not found at %s", generator)
		end

		local argv = {
			"--database", paths.database,
			"--output", paths.generated,
			"--include-root", path.join(target:scriptdir(), target:values("toast.reflect_root") or "src"),
			"--register-fn", target:values("toast.register_fn") or "registerModuleTypes",
			"--module", module,
			"--namespace", target:values("toast.namespace") or "toast",
			"--api-macro", target:values("toast.api_macro") or "TOAST_API",
			"--lua-stubs", paths.lua_stubs,
			"--event-lua-stubs", paths.event_stubs,
		}
		if target:values("toast.lua_sources") then
			table.insert(argv, "--lua-sources")
		end
		for _, input in ipairs(table.wrap(target:values("toast.reflect_input") or "src")) do
			table.insert(argv, "--input")
			table.insert(argv, path.join(target:scriptdir(), input))
		end

		if option.get("verbose") then
			cprint("${dim}reflection %s", module)
		end
		os.vrunv(generator, argv)
	end)

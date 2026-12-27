--[[
 * @file extension.lua
 * @author Xein
 * @date 28 Nov 2026
 * @brief The toast.extension rule: turns a folder with a .toast manifest into an engine extension
]]

--- Builds an engine extension (a shared library the engine loads at startup)
---
--- Everything is driven by the .toast manifest next to the xmake.lua: `id`
--- becomes the library name (dots and dashes turned into underscores, so
--- com.mafia.physics builds com_mafia_physics.dll), and `namespace` names the
--- export macro (`PHYSICS_API` for namespace "physics"). Put that macro on
--- anything in a header that other extensions should be able to call.
---
--- The rule pulls in toast.sdk (engine headers and libs), toast.format (clang-format
--- before each build; opt out with `set_values("toast.format", false)`), toast.public_headers
--- (mirrors headers that use the export macro into include/), toast.reflect
--- (runs the reflection generator) and toast.extensions (builds and links the
--- extensions you depend on).
---
--- `xmake install -o <dir>` lays the extension out the way the engine and editor
--- expect: bin/ (DLL and PDB), lib/ (import library), include/, assets/, the
--- manifest, reflect.json, and the Lua stubs renamed to <namespace>.types.d.lua
--- and <namespace>.events.d.lua.
---@value toast.public_headers string[] Extra headers to publish even though they don't use the export macro (see add_toast_public_headers)
---@value toast.bin_files string[] Extra runtime files copied into bin/ on install (see add_toast_bin_files)
---@value toast.reflect_input string[] Folders the reflection generator scans, relative to the xmake.lua; default "src"
---@value toast.reflect_root string Include root used for the generated #include lines, default "src"
---@value toast.format_dirs string[] Folders clang-format walks besides the target's own sources, default "src"
---@usage
--- includes(path.join(os.getenv("TOAST_SDK"), "xmake"))
---
--- target("my_extension")
---     add_rules("toast.extension")
---     add_files("src/**.cpp")
rule("toast.extension")
	add_deps("toast.sdk", "toast.public_headers", "toast.reflect", "toast.extensions", "toast.format", "toast.symbols")

	on_load(function(target)
		import("toast.manifest")

		local m = manifest.load(target:scriptdir())
		target:data_set("toast.manifest", m)

		target:set("kind", "shared")
		target:set("basename", m.library)

		-- The export macro has to mean three different things: dllexport while
		-- building this extension, dllimport for everyone who includes its headers,
		-- and default visibility on GCC/Clang. So the private define and the
		-- interface define differ on Windows. TOAST_EXPORT_<NS> lets a header
		-- check "am I being compiled inside my own extension?" when it needs to.
		local macro = m.namespace:upper() .. "_API"
		target:set("values", "toast.api_macro", macro)
		target:add("defines", "TOAST_EXPORT_" .. m.namespace:upper())
		if target:is_plat("windows") then
			target:add("defines", macro .. "=__declspec(dllexport)", { public = false })
			target:add("defines", macro .. "=__declspec(dllimport)", { interface = true })
			-- Only the file name of the .pdb goes in the DLL
			-- Debuggers then open the one next to the DLL they loaded
			target:add("shflags", "/PDBALTPATH:%_PDB%", { force = true })
		else
			target:add("defines", macro .. "=__attribute__((visibility(\"default\")))", { public = true })
		end
		if target:is_plat("linux") then
			target:add("shflags", "-Wl,-soname,lib" .. m.library .. ".so", { force = true })
		end

		target:set("values", "toast.module", m.id)
		target:set("values", "toast.namespace", m.namespace)
		target:set("values", "toast.register_fn", "registerModuleTypes")
		target:set("values", "toast.lua_sources", true)
		target:add("includedirs", path.join(target:scriptdir(), "src"))
		-- after_link moves the import library here so targets that add_deps this one link from it
		target:add("linkdirs", path.join(target:targetdir(), "lib"), { interface = true })
	end)

	-- MSVC drops the .lib/.exp next to the DLL. Moving them into lib/ keeps the
	-- bin folder clean (it's what gets copied into games) and matches the
	-- interface linkdir set in on_load, so dependents find the import library.
	after_link(function(target)
		if target:is_plat("windows") then
			local lib = path.join(target:targetdir(), "lib")
			os.mkdir(lib)
			for _, e in ipairs({ ".lib", ".exp" }) do
				local file = path.join(target:targetdir(), target:basename() .. e)
				if os.isfile(file) then
					os.mv(file, path.join(lib, path.filename(file)))
				end
			end
		end
	end)

	-- Install writes the extension in the layout the engine's extension loader and
	-- the editor both read. In order: binaries, the import library, public
	-- headers and assets, the manifest, then the reflection database and Lua
	-- stubs (renamed per namespace so two extensions' stubs can share one folder),
	-- and finally any extra runtime files, which also go to the game's bin
	-- folder when toast_bin is set.
	on_install(function(target)
		local manifest = target:data("toast.manifest")
		local out = target:installdir()
		local root = target:scriptdir()

		os.mkdir(path.join(out, "bin"))
		os.cp(target:targetfile(), path.join(out, "bin"))
		local pdb = target:symbolfile()
		if pdb and os.isfile(pdb) then
			os.cp(pdb, path.join(out, "bin"))
		end
		if target:is_plat("windows") then
			local implib = path.join(target:targetdir(), "lib", target:basename() .. ".lib")
			if os.isfile(implib) then
				os.mkdir(path.join(out, "lib"))
				os.cp(implib, path.join(out, "lib"))
			end
		end

		if os.isdir(path.join(root, "include")) then
			os.cp(path.join(root, "include"), out)
		end
		if os.isdir(path.join(root, "assets")) then
			os.cp(path.join(root, "assets"), out)
		end
		os.cp(manifest.file, out)

		local paths = target:data("toast.reflect.paths")
		if paths and os.isfile(paths.database) then
			os.cp(paths.database, path.join(out, "reflect.json"))
			for _, stub in ipairs({ paths.lua_stubs, paths.event_stubs }) do
				if os.isfile(stub) then
					os.mkdir(path.join(out, "lua"))
					os.cp(stub, path.join(out, "lua", manifest.namespace .. "." .. path.filename(stub)))
				end
			end
		end

		import("core.project.config")
		local project_bin = config.get("toast_bin")
		for _, file in ipairs(table.wrap(target:values("toast.bin_files"))) do
			-- package files come with their absolute path, the extension's own are relative to it
			for _, f in ipairs(os.files(path.is_absolute(file) and file or path.join(root, file))) do
				os.cp(f, path.join(out, "bin"))
				if project_bin and #project_bin > 0 then
					os.mkdir(project_bin)
					os.cp(f, project_bin)
				end
			end
		end
	end)

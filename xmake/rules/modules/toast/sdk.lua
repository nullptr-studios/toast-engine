--[[
 * @file sdk.lua
 * @author Xein
 * @date 14 Dec 2026
 * @brief Finds the engine SDK and wires a target up to it (headers, import library, Tracy, DLLs)
]]

import("core.project.config")
import("core.package.package")

--- Returns the engine SDK folder
---
--- TOAST_SDK is checked before the cached `--toast_sdk` option because the editor
--- sets the variable when it builds a project, and an old `xmake f` run shouldn't
--- win over it. Raises when neither is set.
---@return string The SDK folder
-- the editor TOAST_SDK wins over a cached --toast_sdk
function dir()
	local sdk = os.getenv("TOAST_SDK")
	if not sdk or #sdk == 0 then
		sdk = config.get("toast_sdk")
	end
	if not sdk or #sdk == 0 then
		raise("toast: set TOAST_SDK or pass --toast_sdk with the folder of the Toast Engine SDK")
	end
	return sdk
end

--- Tells whether a target builds inside the engine repo itself
---@param target target The xmake target
---@return boolean True when the target depends on the toast-engine target directly
-- inside the engine repo add_deps("toast-engine") already gives headers, links and dlls
function intree(target)
	return table.contains(table.wrap(target:get("deps")), "toast-engine")
end

--- Points a target at the SDK: C++23, the MSVC runtime and warning flags the
--- engine was built with, the include and lib folders, and toast_engine
---
--- If the SDK was built with Tracy, xmake/tracy_defines.txt lists the defines it
--- used. They're replayed here, because an extension that disagrees with the engine
--- about TRACY_ENABLE gets zones that don't line up, or crashes.
---@param target target The xmake target
function apply(target)
	if intree(target) then
		return
	end
	local sdk = dir()
	target:set("languages", "cxx23")
	if target:is_plat("windows") then
		target:set("runtimes", "MD")
		target:add("defines", "NOMINMAX", "WIN32_LEAN_AND_MEAN")
		target:add("cxflags", "/wd4251", "/wd4275", "/utf-8", { tools = { "cl", "clang_cl" } })
	else
		target:add("cxflags", "-Wno-attributes")
	end
	target:add("includedirs", path.join(sdk, "include"))
	target:add("linkdirs", path.join(sdk, "lib"))
	if not target:is_plat("windows") then
		target:add("linkdirs", sdk)
	end
	target:add("links", "toast_engine")

	local tracy = path.join(sdk, "xmake", "tracy_defines.txt")
	if os.isfile(tracy) then
		for define in io.readfile(tracy):gmatch("[^\r\n]+") do
			target:add("defines", define)
		end
		if target:is_plat("windows") then
			target:add("defines", "TRACY_IMPORTS")
		end
		target:add("links", "TracyClient")
	end
end

--- Copies the engine DLLs next to the target so it starts without PATH tweaks
---@param target target The xmake target
-- the dlls sit at the top of an sdk, as in the engine build folder; bin/ is the old install layout
function copy_binaries(target)
	if intree(target) then
		return
	end
	local root = dir()
	local from = os.isfile(path.join(root, "toast_engine.dll")) and root or path.join(root, "bin")
	os.trycp(path.join(from, "*.dll"), target:targetdir())
end

--- Copies the shared libraries of every package the target uses, dependencies included, to a folder
---@param target target The xmake target
---@param outdir string The folder to copy to
function copy_shared_libs(target, outdir)
	if target:is_plat("windows", "mingw") then
		return
	end
	local packages = path.absolute(package.installdir())
	for _, pkg in ipairs(target:orderpkgs()) do
		-- libfiles also lists the libraries of the package's own dependencies
		for _, lib in ipairs(table.wrap(pkg:get("libfiles"))) do
			local name = path.filename(lib)
			local shared = name:endswith(".so") or name:find(".so.", 1, true) or name:endswith(".dylib")
			if shared and path.absolute(lib):startswith(packages .. path.sep()) then
				os.cp(lib, outdir .. "/", { symlink = true, force = true })
			end
		end
	end
end

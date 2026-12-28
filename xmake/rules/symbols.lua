--[[
 * @file symbols.lua
 * @author Xein
 * @date 25 Dec 2026
 * @brief The toast.symbols rule: one PDB per target, in a pdb/ folder next to lib/
]]

--- Keeps the PDBs of a Windows build in `pdb/`, one for each target
---
--- toast.extension and toast.tests pull it in
---
--- It does nothing on other platforms or in release mode
---@usage
--- target("my_tool")
---     set_kind("binary")
---     add_rules("toast.symbols")
rule("toast.symbols")
	on_load(function(target)
		if not target:is_plat("windows") or not is_mode("debug", "releasedbg") then
			return
		end
		if not target:get("symbols") then
			target:set("symbols", "debug", "embed")
		end
		local symbolfile = target.symbolfile
		target.symbolfile = function(self)
			local file = symbolfile(self)
			return path.join(path.directory(file), "pdb", path.filename(file))
		end
	end)

	before_link(function(target)
		if target:is_plat("windows") and (target:is_shared() or target:is_binary()) then
			os.mkdir(path.join(target:targetdir(), "pdb"))
		end
	end)

	-- the ones a build from before this rule left behind
	after_link(function(target)
		if target:is_plat("windows") and is_mode("debug", "releasedbg") then
			local name = path.filename(target:symbolfile())
			os.tryrm(path.join(target:targetdir(), name))
			os.tryrm(path.join(target:targetdir(), "compile." .. name))
		end
	end)

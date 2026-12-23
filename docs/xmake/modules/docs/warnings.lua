--[[
 * @file warnings.lua
 * @brief Sorts doxygen's warnings.log into the ones that fail a strict build and the ones that don't.
]]

import("docs.common", { rootdir = path.join(os.scriptdir(), "..") })

--- Joins every C++ file of some folders into one string, to look names up in
---@param dirs string[]
---@return string
local function _read_sources(dirs)
	local parts = {}
	for _, dir in ipairs(dirs) do
		for _, file in ipairs(os.files(path.join(dir, "**.?pp"))) do
			table.insert(parts, io.readfile(file))
		end
	end
	return table.concat(parts, "\n")
end

--- Lowercase path with forward slashes, for prefix checks
local function _normal(text)
	return (text:gsub("\\", "/"):lower())
end

--- Sorts the warnings of a doxygen run
---
--- Three kinds never fail a build:
--- - the cppreference tag file lists symbols doxygen can't match (std::experimental and friends);
---   those are about the third-party file, not our docs
--- - "graph not generated, too many nodes" is the Doxyfile's DOT_GRAPH_MAX_NODES cap doing its job:
---   a graph of 100 boxes helps nobody
--- - the engine's own tools and the extensions (which live in their own repos) don't have to document
---   every item, so "not documented" is let through there; any other warning, like a broken reference, still fails
---@param log string path of warnings.log
---@return table { failing = string[], noise = integer, capped = integer, relaxed = integer }
function classify(log)
	local result = { failing = {}, noise = 0, capped = 0, relaxed = 0 }
	if not os.isfile(log) then
		return result
	end

	local tools_dir = path.join(common.root(), "tools")
	local extension_dirs = {}
	for _, dir in ipairs((common.extensions())) do
		table.insert(extension_dirs, path.join(dir, "src"))
	end
	local prefixes = {}
	for _, dir in ipairs(table.join({ tools_dir }, extension_dirs)) do
		table.insert(prefixes, _normal(dir) .. "/")
	end

	local tools_text, extensions_text
	local function is_relaxed(line)
		if not (line:find("not documented", 1, true) or line:find("Documentation for enum member", 1, true)) then
			return false
		end
		local lower = _normal(line)
		for _, prefix in ipairs(prefixes) do
			if lower:startswith(prefix) then
				return true
			end
		end

		-- "<finish>:1: warning: parameters of member console::Progress::finish are not documented" has no file,
		-- and an override without docs is reported at the base class, so look the name up in the sources
		local member = line:match("warning: parameters of member (.+) are not documented")
		if not member then
			return false
		end
		local names = member:split("::", { plain = true })
		local call, owner = names[#names] .. "(", names[#names - 1]

		-- extensions put everything in a namespace of their own; a specialization of an engine template
		-- (toast::lua::Convert< steam::timeline::Event >) belongs to the namespace of its argument
		local namespace = member:match("<%s*([%w_]+)::") or names[1]
		extensions_text = extensions_text or _read_sources(extension_dirs)
		if #names > 1 and namespace ~= "toast" and extensions_text:find("namespace " .. namespace, 1, true)
			and extensions_text:find(call, 1, true) then
			return true
		end
		if not line:startswith("<") then
			return false
		end
		tools_text = tools_text or _read_sources({ tools_dir })
		return tools_text:find(call, 1, true) ~= nil and (owner == nil or tools_text:find(owner, 1, true) ~= nil)
	end

	for line in io.lines(log) do
		if line:find("warning:", 1, true) then
			if line:find("tag.xml", 1, true) then
				result.noise = result.noise + 1
			elseif line:find("not generated, too many nodes", 1, true) then
				result.capped = result.capped + 1
			elseif is_relaxed(line) then
				result.relaxed = result.relaxed + 1
			else
				table.insert(result.failing, line)
			end
		end
	end
	return result
end

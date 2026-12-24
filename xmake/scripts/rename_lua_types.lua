--[[
 * @file rename_lua_types.lua
 * @author Xein
 * @date 23 Dec 2026
 * @brief Qualifies the node type markers a game's Lua scripts use: `VoxelNode` becomes `voxel.VoxelNode`, `Panel` `ui.Panel`
 *
 *     xmake lua xmake/scripts/rename_lua_types.lua <project folder> [folder...]
 *
 * An extension's types live under the table of its namespace (`setQualified` in
 * `toast/scripting/lua_state.cpp`). The names come from the reflection of the
 * extensions the project ran with (`.toast/cache/reflect/*.json`), so run the
 * project once first. Folders are relative to the project, `assets` by default.
]]

import("core.base.json")

--- Reads the node types that need a namespace in front
---@param folder string Project folder
---@return table<string, string> Namespace by type name
local function read_names(folder)
	local names = {}
	for _, file in ipairs(os.files(path.join(folder, ".toast", "cache", "reflect", "*.json"))) do
		if path.filename(file) ~= "type_index.json" then
			for _, node in ipairs(json.loadfile(file).nodes or {}) do
				-- a missing namespace loads as json.null, which isn't a string
				local namespace = node.namespace
				if type(namespace) == "string" and #namespace > 0 and namespace ~= "toast" then
					names[node.name] = namespace
				end
			end
		end
	end
	return names
end

--- Qualifies the type names in a piece of code without strings or comments
---
--- A name is left alone after a dot, a colon or as part of a longer word, and
--- when it's being assigned or called.
---@param code string The code
---@param names table<string, string> Namespace by type name
---@return string
local function qualify(code, names)
	local out, at = {}, 1
	while true do
		local first, last = code:find("[%w_\128-\255]+", at)
		if not first then
			break
		end
		local word = code:sub(first, last)
		local namespace = names[word]
		table.insert(out, code:sub(at, first - 1))
		if namespace and not code:sub(first - 1, first - 1):match("[.:]") and not code:match("^%s*[=(]", last + 1) then
			table.insert(out, namespace .. ".")
		end
		table.insert(out, word)
		at = last + 1
	end
	table.insert(out, code:sub(at))
	return table.concat(out)
end

--- Finds the end of a quoted string
---@param line string The line
---@param first number Position of the opening quote
---@return number|nil Position of the closing quote, or nil when the line ends first
local function string_end(line, first)
	local mark = line:sub(first, first)
	local i = first + 1
	while i <= #line do
		local c = line:sub(i, i)
		if c == "\\" then
			i = i + 1
		elseif c == mark then
			return i
		end
		i = i + 1
	end
	return nil
end

--- Qualifies the type names in one line, skipping strings and everything after `--`
---@param line string The line
---@param names table<string, string> Namespace by type name
---@return string
local function rename_line(line, names)
	local out, at, from = {}, 1, 1
	while true do
		local first = line:find("[\"'%-]", from)
		if not first then
			break
		end
		if line:sub(first, first) == "-" then
			if line:sub(first + 1, first + 1) == "-" then
				return table.concat(out) .. qualify(line:sub(at, first - 1), names) .. line:sub(first)
			end
			from = first + 1
		else
			local last = string_end(line, first)
			if last then
				table.insert(out, qualify(line:sub(at, first - 1), names))
				table.insert(out, line:sub(first, last))
				at = last + 1
			end
			from = (last or first) + 1
		end
	end
	return table.concat(out) .. qualify(line:sub(at), names)
end

--- Rewrites the scripts
---@param folder string Project folder
---@param ... string Folders to rewrite, relative to the project
function main(folder, ...)
	if not folder then
		raise("usage: xmake lua xmake/scripts/rename_lua_types.lua <project folder> [folder...]")
	end
	folder = path.absolute(folder)
	local folders = table.pack(...)
	if #folders == 0 then
		folders = { "assets" }
	end

	local names = read_names(folder)
	if table.empty(names) then
		raise("no extension types in %s, run the project once first", path.join(folder, ".toast", "cache", "reflect"))
	end

	local changed = 0
	for _, name in ipairs(folders) do
		for _, file in ipairs(os.files(path.join(folder, name, "**.lua"))) do
			-- binary mode keeps the file's own line endings
			local text = io.readfile(file, { encoding = "binary" })
			local renamed = text:gsub("[^\n]+", function(line)
				return rename_line(line, names)
			end)
			if renamed ~= text then
				io.writefile(file, renamed, { encoding = "binary" })
				changed = changed + 1
			end
		end
	end
	print("%d files changed", changed)
end

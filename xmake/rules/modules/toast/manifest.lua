--[[
 * @file manifest.lua
 * @author Xein
 * @date 14 Dec 2026
 * @brief Reads the top of a .toast manifest without a TOML parser
 *
 * xmake's sandbox has no TOML reader, and the build only needs a handful of
 * top-level keys (id, namespace, version, dependencies), so this module pulls
 * them out with patterns. Anything after the first [section] header is ignored.
 * Results are cached per folder for the whole xmake run.
]]

local cache = {}

local function scan(dir)
	for _, file in ipairs(os.files(path.join(dir, "*.toast"))) do
		for line in io.readfile(file):gmatch("[^\r\n]+") do
			if line:match("^%s*id%s*=") then
				return file
			end
		end
	end
end

--- Finds the manifest for a folder
---
--- A manifest is any *.toast file with an `id =` line. Game projects keep their
--- C++ in lib/, next to the project's .toast, so a folder called lib also looks
--- one level up.
---@param dir string Folder to look in
---@return string|nil Path of the manifest, or nil
-- the game code in lib is described by the project file next to it
function find(dir)
	local file = scan(dir)
	if not file and path.filename(path.normalize(path.absolute(dir))) == "lib" then
		file = scan(path.directory(path.normalize(path.absolute(dir))))
	end
	return file
end

--- Tells whether a dependency string is a git URL rather than a folder
---@param target string The dependency text
---@return boolean
function is_url(target)
	return target:find("://", 1, true) ~= nil or target:startswith("git@")
end

--- Parses one entry of the manifest's `dependencies` list
---
--- `"https://github.com/me/toast-input v1.2"` gives `{url, version}`. A folder
--- gives `{path}`, resolved against the manifest's own folder.
---@param text string The entry as written
---@param base string Folder the manifest lives in
---@return table `{url=, version=}` or `{path=}`
-- a url may carry its version after a space, a folder is the whole text
function dependency(text, base)
	text = text:trim()
	if is_url(text) then
		local url, version = text:match("^(%S+)%s+(%S+)$")
		return { url = url or text, version = version }
	end
	return { path = path.normalize(path.absolute(text, base)) }
end

local function strings(text)
	local list = {}
	local at = 1
	while true do
		local first, last, quote = text:find("([\"'])", at)
		if not first then
			break
		end
		local close = text:find(quote, last + 1, true)
		if not close then
			break
		end
		table.insert(list, text:sub(last + 1, close - 1))
		at = close + 1
	end
	return list
end

--- Reads a folder's manifest, or returns nil when there is none
---
--- The result has every top-level `key = "string"` pair, plus `file`, `dir`,
--- `dependencies` (parsed with dependency()) and `library` (the id with dots and
--- dashes turned into underscores, which is the DLL's base name).
---@param dir string Folder to read
---@return table|nil The manifest fields
-- only the top level keys before the first section matter here
function read(dir)
	dir = path.normalize(path.absolute(dir))
	if cache[dir] then
		return cache[dir]
	end
	local file = find(dir)
	if not file then
		return nil
	end

	local lines = {}
	for line in io.readfile(file):gmatch("[^\r\n]*") do
		if line:match("^%s*%[[%w_%.]+%]%s*$") then
			break
		end
		-- comments go so a quote or bracket in them is not read as a value
		table.insert(lines, (line:gsub("^%s*#.*$", "")))
	end
	local top = table.concat(lines, "\n")

	-- The leading "\n" lets the patterns anchor on line starts: Lua patterns
	-- have no multiline ^, so every key is matched as "newline, spaces, key".
	local m = { file = file, dir = dir, dependencies = {} }
	for _, pattern in ipairs({ '\n%s*([%w_]+)%s*=%s*"([^"\n]*)"', "\n%s*([%w_]+)%s*=%s*'([^'\n]*)'" }) do
		for key, value in ("\n" .. top):gmatch(pattern) do
			m[key] = value
		end
	end
	local list = top:match("dependencies%s*=%s*%[(.-)%]")
	if list then
		for _, text in ipairs(strings(list)) do
			table.insert(m.dependencies, dependency(text, path.directory(file)))
		end
	end
	if m.id then
		m.library = m.id:gsub("[%.%-]", "_")
	end
	cache[dir] = m
	return m
end

--- Like read(), but raises when the manifest is missing or has no id or namespace
---@param dir string Folder to read
---@return table The manifest fields
function load(dir)
	local m = read(dir)
	if not m then
		raise("toast: no manifest in %s (a .toast file with an `id`)", dir)
	end
	if not m.id or not m.namespace then
		raise("toast: %s needs `id` and `namespace`", m.file)
	end
	return m
end

--- Returns the repository name at the end of a git URL ("toast-input" for
--- https://github.com/me/toast-input.git)
---@param url string The git URL
---@return string
function repo_name(url)
	return url:gsub("%.git$", ""):gsub("[/\\]+$", ""):match("([^/\\]+)$")
end

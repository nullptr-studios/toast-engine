--[[
 * @file common.lua
 * @brief Paths and tool lookup shared by every `xmake docs` action.
]]

import("lib.detect.find_program")

-- Resolved once, at load time. Inside a function os.scriptdir() answers for
-- whichever script is running at that moment (the task file, when called from
-- `xmake docs`), not for this module, so it can't be asked later.
-- docs/xmake/modules/docs/common.lua -> four levels up is the repo root.
local ROOT = path.normalize(path.join(os.scriptdir(), "..", "..", "..", ".."))

--- Absolute path of the toast-engine checkout.
---@return string
function root()
	return ROOT
end

--- Where the build output goes (build/docs).
---@return string
function outdir()
	return path.join(root(), "build", "docs")
end

--- Finds the toast-editor checkout or stops with a useful message.
---
--- Looks at, in order: the --editor option, TOAST_EDITOR_DIR, a toast-editor
--- folder inside toast-engine (that's where CI checks it out), and a sibling
--- folder next to toast-engine (the usual local layout).
---@param explicit string? value of --editor
---@return string
function editor(explicit)
	local candidates = {
		explicit,
		os.getenv("TOAST_EDITOR_DIR"),
		path.join(root(), "toast-editor"),
		path.join(path.directory(root()), "toast-editor"),
	}
	-- numeric loop, not ipairs: the first two entries are often nil, and ipairs
	-- stops at the first nil it sees
	for i = 1, 4 do
		local c = candidates[i]
		if c and #c > 0 and os.isfile(path.join(c, "editor.toast")) then
			return path.normalize(path.absolute(c))
		end
	end
	raise("can't find the toast-editor checkout. Pass --editor=<path> or set TOAST_EDITOR_DIR "
		.. "(locally it usually sits next to toast-engine).")
end

--- The official extensions whose sources and pages are part of the site.
local EXTENSIONS = { "toast-curves", "toast-discord", "toast-fmod", "toast-input", "toast-steamworks" }

--- Finds the checkouts of the official extensions.
---
--- Looks in TOAST_EXTENSIONS_DIR, then inside toast-engine (where CI checks them
--- out), then next to it (the usual local layout). One that isn't there is left
--- out of the result, and the build says so.
---@return string[] found absolute paths
---@return string[] missing names that weren't found
function extensions()
	local found, missing = {}, {}
	local parents = { os.getenv("TOAST_EXTENSIONS_DIR") or root(), root(), path.directory(root()) }
	for _, name in ipairs(EXTENSIONS) do
		local dir
		for _, parent in ipairs(parents) do
			local c = path.join(parent, name)
			if not dir and os.isdir(path.join(c, "src")) then
				dir = path.normalize(path.absolute(c))
			end
		end
		table.insert(dir and found or missing, dir or name)
	end
	return found, missing
end

--- Source folders of the found extensions, as the list doxygen's INPUT takes.
---@return string
function extension_inputs()
	local out = {}
	for _, dir in ipairs((extensions())) do
		table.insert(out, (path.join(dir, "src"):gsub("\\", "/")))
	end
	return table.concat(out, " ")
end

--- Finds a program on PATH or in the usual Windows install folder.
---@param name string executable name without extension
---@param hint string? extra folder to look in
---@return string?
function tool(name, hint)
	local paths = {}
	if hint then
		table.insert(paths, hint)
	end
	return find_program(name, { paths = paths, check = function() end })
end

--- doxygen, or a clear error if it isn't installed.
---@return string
function doxygen()
	local p = tool("doxygen", "C:/Program Files/doxygen/bin")
	if not p then
		raise("doxygen not found. Install 1.18 or newer (winget install DimitriVanHeesch.Doxygen).")
	end
	return p
end

--- Graphviz dot, or a clear error.
---@return string
function dot()
	local p = tool("dot", "C:/Program Files/Graphviz/bin")
	if not p then
		raise("graphviz 'dot' not found (winget install Graphviz.Graphviz).")
	end
	return p
end

--- Version string for the page header: TOAST_VERSION, else the latest git tag, else 3.0.0.
---@return string
function version()
	local v = os.getenv("TOAST_VERSION")
	if v and #v > 0 then
		return v
	end
	local out = try {
		function()
			return os.iorunv("git", { "describe", "--tags", "--abbrev=0" }, { curdir = root() })
		end,
	}
	if out and #out:trim() > 0 then
		return out:trim()
	end
	return "3.0.0"
end

--- Collects files under base matching any of the patterns (xmake glob syntax).
---
--- Build output, IDE folders and the vendored theme are always skipped.
---@param base string
---@param patterns string[] e.g. { "docs/pages/**.md" }
---@return string[]
function collect(base, patterns)
	local seen, out = {}, {}
	for _, pattern in ipairs(patterns) do
		for _, f in ipairs(os.files(path.join(base, pattern))) do
			local rel = path.relative(f, base):gsub("\\", "/")
			local skip = false
			for _, part in ipairs({ "build/", ".xmake/", "bin/", "obj/", "node_modules/", "docs/theme/" }) do
				if rel:startswith(part) or rel:find("/" .. part, 1, true) then
					skip = true
				end
			end
			if not skip and not seen[f] then
				seen[f] = true
				table.insert(out, f)
			end
		end
	end
	table.sort(out)
	return out
end

--- Splits a file into lines without dropping empty ones.
---@param text string
---@return string[]
function lines(text)
	local out = {}
	for line in (text .. "\n"):gmatch("([^\n]*)\n") do
		table.insert(out, (line:gsub("\r$", "")))
	end
	return out
end

--- Relative path for messages, from the folder that holds both repos.
---@param file string
---@return string
function pretty(file)
	return path.relative(file, path.directory(root())):gsub("\\", "/")
end

--[[
 * @file check.lua
 * @brief `xmake docs check <paths...>`: doxygen warnings for just these paths, in about a second.
 *
 * Use it while documenting one folder. It runs doxygen with the site's
 * settings minus HTML and graphs, writes nothing into build/docs, and prints
 * only the warnings for the paths you asked about.
]]

import("docs.common", { rootdir = path.join(os.scriptdir(), "..") })

---@param args string[] files or folders, relative to the current directory or absolute
---@return integer number of warnings
function main(args, opt)
	if not args or #args == 0 then
		raise("usage: xmake docs check <file-or-folder> [...]")
	end
	local root = common.root()
	local tmp = os.tmpfile() .. "_doxy"
	os.mkdir(tmp)

	local targets, quoted = {}, {}
	for _, a in ipairs(args) do
		local t = path.normalize(path.absolute(a, os.workingdir())):gsub("\\", "/")
		table.insert(targets, t:lower())
		table.insert(quoted, '"' .. t .. '"')
	end
	-- groups.dox always goes in, otherwise every @ingroup would warn
	table.insert(quoted, '"' .. path.join(root, "docs", "pages", "groups.dox"):gsub("\\", "/") .. '"')

	-- @INCLUDE pulls in the real Doxyfile, and the lines after it override it
	local log = path.join(tmp, "warnings.log"):gsub("\\", "/")
	local config = path.join(tmp, "Doxyfile")
	io.writefile(config, table.concat({
		"@INCLUDE = " .. path.join(root, "docs", "Doxyfile"):gsub("\\", "/"),
		"INPUT = " .. table.concat(quoted, " "),
		"OUTPUT_DIRECTORY = " .. tmp:gsub("\\", "/"),
		"WARN_LOGFILE = " .. log,
		"WARN_AS_ERROR = NO",
		"GENERATE_HTML = NO",
		"GENERATE_XML = NO",
		"GENERATE_TAGFILE =",
		"TAGFILES =",
		"HAVE_DOT = NO",
		"SOURCE_BROWSER = NO",
		"USE_MDFILE_AS_MAINPAGE =",
		"QUIET = YES",
	}, "\n") .. "\n")

	local envs = {
		TOAST_EDITOR_DIR = os.getenv("TOAST_EDITOR_DIR") or path.join(path.directory(root), "toast-editor"),
		TOAST_EXTENSION_INPUTS = "",
		TOAST_VERSION = "dev",
		TOAST_DOCS_GENERATED = "",
		TOAST_DOCS_WARN_AS_ERROR = "NO",
		TOAST_DOT_PATH = "",
	}
	os.iorunv(common.doxygen(), { config }, { curdir = root, envs = envs })

	local keep = {}
	if os.isfile(log) then
		for line in io.lines(log) do
			local low = line:gsub("\\", "/"):lower()
			-- references to manual pages resolve in the full build, not here
			local page_ref = low:find("unable to resolve reference", 1, true)
				and (low:find("manual_", 1, true) or low:find("tutorial_", 1, true) or low:find("arch_", 1, true)
					or low:find("editor_", 1, true) or low:find("tools_", 1, true) or low:find("scripting_", 1, true)
					or low:find("lua_", 1, true) or low:find("ext_", 1, true))
			local ours = false
			for _, t in ipairs(targets) do
				if low:find(t, 1, true) then
					ours = true
				end
			end
			if not page_ref and (ours or not low:match("^%a:/") and not low:startswith("/")) then
				table.insert(keep, line)
			end
		end
	end
	os.tryrm(tmp)

	for _, line in ipairs(keep) do
		print(line)
	end
	print(string.format("   %d warnings", #keep))
	return #keep
end

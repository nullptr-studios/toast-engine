--[[
 * @file build_assets_db.lua
 * @author Xein
 * @date 23 Dec 2026
 * @brief Builds a project's `.toast/cache/assets.db` from its `.meta` files, the way the editor does
 *
 *     xmake lua xmake/scripts/build_assets_db.lua <project folder>
 *
 * For running a project the editor hasn't opened: in the dev load mode the
 * player reads the asset manifest from that database. Each name in the
 * `databases` list of `config/project.toml` is a folder of the project.
 *
 * It needs the sqlite3 shell, either the one from the engine's own sqlite3
 * package (configure the engine first) or one on the PATH.
]]

import("core.project.config")
import("core.project.project")
import("lib.detect.find_tool")

local SCHEMA = [[
CREATE TABLE assets (uid TEXT PRIMARY KEY, type TEXT NOT NULL, db TEXT NOT NULL, path TEXT NOT NULL,
 artwork_id TEXT, output_name TEXT, output_hash TEXT, created_at TEXT NOT NULL, modified_at TEXT,
 meta_mtime INTEGER NOT NULL DEFAULT 0);
]]

--- Finds the sqlite3 shell
---@return string Path of the program, raises when there is none
local function sqlite3()
	config.load()
	local package = project.required_package("sqlite3")
	local dir = package and package:installdir()
	local program = dir and path.join(dir, "bin", is_host("windows") and "sqlite3.exe" or "sqlite3")
	if program and not os.isfile(program) then
		program = nil
	end
	if not program then
		local tool = find_tool("sqlite3", { check = "-version" })
		program = tool and tool.program
	end
	if not program then
		raise("no sqlite3 shell found, configure the engine with `xmake f` or put sqlite3 on the PATH")
	end
	return program
end

--- Returns the part of a TOML file before its first table, without whole-line comments
---@param file string The TOML file
---@return string The text, with a newline in front so patterns can anchor on line starts
local function toml_top(file)
	local lines = { "" }
	for line in io.readfile(file):gmatch("[^\r\n]+") do
		if line:match("^%s*%[+[%w_%-%.\"]+%]+%s*$") or line:match("^%s*%[+[%w_%-%.\"]+%]+%s*#") then
			break
		end
		if not line:match("^%s*#") then
			table.insert(lines, line)
		end
	end
	return table.concat(lines, "\n")
end

--- Reads one top-level string of a TOML file
---@param top string Text from toml_top()
---@param key string The key
---@return string|nil The value, or nil when it's missing or not a string
local function toml_string(top, key)
	return top:match("\n%s*" .. key .. '%s*=%s*"([^"\n]*)"') or top:match("\n%s*" .. key .. "%s*=%s*'([^'\n]*)'")
end

--- Quotes a string for SQL
---@param text string The text
---@return string
local function quote(text)
	return "'" .. text:gsub("'", "''") .. "'"
end

--- Builds the database
---@param folder string Project folder, the one with `config/project.toml`
function main(folder)
	if not folder then
		raise("usage: xmake lua xmake/scripts/build_assets_db.lua <project folder>")
	end
	folder = path.absolute(folder)
	local settings = path.join(folder, "config", "project.toml")
	if not os.isfile(settings) then
		raise("%s does not exist", settings)
	end

	local databases = {}
	local list = toml_top(settings):match("\n%s*databases%s*=%s*%[(.-)%]")
	if list then
		for _, name in list:gmatch("([\"'])(.-)%1") do
			table.insert(databases, name)
		end
	else
		databases = { "assets" }
	end

	local sql = { SCHEMA, "BEGIN;" }
	local count = 0
	for _, name in ipairs(databases) do
		local root = path.join(folder, name)
		for _, file in ipairs(os.files(path.join(root, "**.meta"))) do
			local top = toml_top(file)
			local uid, kind = toml_string(top, "uid"), toml_string(top, "type")
			if uid and kind and #uid > 0 and #kind > 0 then
				local asset = path.relative(file, root):sub(1, -#".meta" - 1):gsub("\\", "/")
				local values = { uid, kind, name, asset, toml_string(top, "created_at") or "", toml_string(top, "modified_at") or "" }
				for i, value in ipairs(values) do
					values[i] = quote(value)
				end
				table.insert(sql, "INSERT OR REPLACE INTO assets (uid, type, db, path, created_at, modified_at, meta_mtime) VALUES (" .. table.concat(values, ", ") .. ", 0);")
				count = count + 1
			else
				print("skipping %s: no uid or type", file)
			end
		end
	end
	table.insert(sql, "COMMIT;\n")

	local program = sqlite3()
	local output = path.join(folder, ".toast", "cache", "assets.db")
	os.mkdir(path.directory(output))
	os.rm(output)
	local script = os.tmpfile() .. ".sql"
	io.writefile(script, table.concat(sql, "\n"))
	os.execv(program, { "-bail", output }, { stdin = script })
	os.tryrm(script)
	print("%d assets in %s", count, output)
end

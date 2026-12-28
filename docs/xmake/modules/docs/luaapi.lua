--[[
 * @file luaapi.lua
 * @brief `xmake docs luaapi`: turn the Lua stubs and the xmake build scripts into doxygen pages.
 *
 * Doxygen can't read Lua, so this does it instead. Two kinds of input:
 *
 * 1. engine/assets/lua/*.d.lua, the LuaLS annotation stubs scripts are written
 *    against. Each file becomes a page `lua_<file>`. The format it reads is the
 *    small subset the stubs use: ---@class, ---@enum, ---@field, ---@type
 *    TypeMarker<...>, ---@param, ---@return, ---@generic, plain --- text, and
 *    `local Proxy = {}` + `function Proxy:method()` definitions.
 *
 * 2. The xmake scripts (xmake/**.lua and the xmake.lua files of both repos).
 *    Every rule, task, target, option and global function with a `---` doc
 *    block above it shows up on the page `xmake_reference`, with ---@param,
 *    ---@return, ---@value (rule/target values) and ---@usage (example) tags.
 *
 *     xmake docs luaapi [outdir]     default outdir: build/docs/generated
]]

import("docs.common", { rootdir = path.join(os.scriptdir(), "..") })

--- Page titles and blurbs for the stub files, in the order they appear.
--- Files that aren't listed still get a page, sorted after these.
local PAGES = {
	{ "toast", "Globals and libraries", "Functions and tables that every script can reach without requiring anything." },
	{ "node", "Node and asset handles", "What `self` is inside a node script, and the handle you get back from find(), parent() and friends." },
	{ "types", "Engine types", "Every reflected node and asset type, with the fields scripts can read and write. Generated from the C++ reflection data." },
	{ "events", "Events", "Event descriptors scripts can subscribe to or send. Generated from the C++ reflection data." },
	{ "signal", "Signals", "Signal objects and how to connect to them from Lua." },
	{ "math", "Math", "Vectors, quaternions, matrices and colors, backed by glm on the C++ side." },
}

-- ---------------------------------------------------------------------------
-- Shared helpers
-- ---------------------------------------------------------------------------

--- Escapes the characters doxygen treats specially inside Markdown tables.
local function esc(s)
	return (s or ""):gsub("|", "\\|"):gsub("<", "&lt;"):gsub(">", "&gt;"):gsub("@", "\\@"):gsub("#", "\\#")
end

--- Escapes `<word>` placeholders in prose ("build/<plat>/<arch>"), which doxygen
--- would read as unknown HTML tags. Code spans are left alone.
local function prose(s)
	local parts = {}
	local i = 1
	while i <= #s do
		local a, b = s:find("`[^`]*`", i)
		local plain = s:sub(i, (a or (#s + 1)) - 1)
		table.insert(parts, (plain:gsub("<([%w_%-%.]+)>", "&lt;%1&gt;")))
		if not a then
			break
		end
		table.insert(parts, s:sub(a, b))
		i = b + 1
	end
	return table.concat(parts)
end

--- Doc lines as one table cell, which can't hold a code block.
local function cell(doc)
	local out, fence = {}, false
	for _, line in ipairs(doc) do
		if line:trim():startswith("```") then
			fence = not fence
		elseif not fence and #line:trim() > 0 then
			table.insert(out, line:trim())
		end
	end
	return table.concat(out, " ")
end

--- Splits "type [description]" into the type and the description.
local function split_desc(text)
	local typ, desc = text:match("^(.-)%s*%[(.*)%]%s*$")
	if typ then
		return typ:trim(), desc:trim()
	end
	return text:trim(), ""
end

--- Splits a comma list at the top level only, so fun(a: T, b: U) stays whole.
local function split_top(text)
	local out, depth, cur = {}, 0, {}
	for ch in text:gmatch(".") do
		if ch:match("[%(<{%[]") then
			depth = depth + 1
		elseif ch:match("[%)>}%]]") then
			depth = depth - 1
		end
		if ch == "," and depth == 0 then
			table.insert(out, table.concat(cur))
			cur = {}
		else
			table.insert(cur, ch)
		end
	end
	local last = table.concat(cur)
	if #last:trim() > 0 then
		table.insert(out, last)
	end
	return out
end

local function anchor(...)
	return (table.concat({ ... }, "_"):lower():gsub("[^%w_]", "_"))
end

-- ---------------------------------------------------------------------------
-- Part 1: LuaLS stubs
-- ---------------------------------------------------------------------------

--- Parses one .d.lua stub into an ordered list of classes.
---
--- It's a line-at-a-time state machine. Annotation lines (---@param etc.)
--- pile up in `pending` until a definition consumes them: a `---@class`
--- starts a new class, a `function A:b()` turns the pending params into a
--- method, and a blank line throws away stray free text so a comment above
--- one function never leaks onto the next.
---@param file string
---@return table[] classes
local function parse_stub(file)
	local classes, order, locals = {}, {}, {}
	local current
	-- the class an open `---@enum` table belongs to, until its closing brace
	local enum_open
	local pending = { doc = {}, params = {}, returns = {}, generics = {}, usage = {} }

	local function klass(name)
		if not classes[name] then
			classes[name] = { name = name, base = "", doc = {}, fields = {}, funcs = {}, marker = false }
			table.insert(order, name)
		end
		return classes[name]
	end
	local function reset()
		pending = { doc = {}, params = {}, returns = {}, generics = {}, usage = {} }
	end

	for _, raw in ipairs(common.lines(io.readfile(file))) do
		local s = raw:trim()

		-- inside an enum table, `name = value,` lines are its values and `}` closes it
		local ename, evalue = s:match("^([%w_]+)%s*=%s*([^,{]+),?$")
		if enum_open and s:startswith("}") then
			enum_open = nil
			current = nil
			reset()

		elseif enum_open and ename then
			table.insert(enum_open.values, { name = ename, value = evalue:trim(), desc = cell(pending.doc) })
			pending.doc = {}

		elseif s:startswith("---@enum") then
			current = klass(s:sub(9):trim())
			current.values = {}
			table.join2(current.doc, pending.doc)
			enum_open = current
			reset()

		elseif s:startswith("---@class") then
			local name, base = s:sub(10):trim():match("^([^:]+):?(.*)$")
			current = klass(name:trim())
			current.base = (base or ""):trim()
			table.join2(current.doc, pending.doc)
			reset()

		elseif s:startswith("---@field") then
			local fname, rest = s:sub(10):trim():match("^(%S+)%s*(.*)$")
			local ftype, desc = split_desc(rest or "")
			if current and fname then
				if ftype:startswith("fun(") then
					-- a function-typed field is a method; unpack its signature so it
					-- renders like the ones written as `function X:y()`
					local f = { name = fname, owner = current.name, sep = ":", params = {}, returns = {}, generics = {}, doc = pending.doc }
					local depth, stop = 1, #ftype
					for k = 5, #ftype do
						local ch = ftype:sub(k, k)
						if ch == "(" then
							depth = depth + 1
						elseif ch == ")" then
							depth = depth - 1
							if depth == 0 then
								stop = k
								break
							end
						end
					end
					local args = ftype:sub(5, stop - 1)
					local ret = ftype:sub(stop + 1):gsub("^%s*:%s*", ""):trim()
					for _, a in ipairs(split_top(args)) do
						local an, at = a:match("^%s*([^:]+):?(.*)$")
						an = (an or ""):trim()
						if an ~= "self" and #an > 0 then
							table.insert(f.params, { name = an, type = (at or ""):trim(), desc = "" })
						end
					end
					if #ret > 0 then
						table.insert(f.returns, { type = ret, desc = desc })
					end
					table.insert(current.funcs, f)
				else
					table.insert(current.fields, { name = fname, type = ftype, desc = #desc > 0 and desc or cell(pending.doc) })
				end
			end
			pending.doc = {}

		elseif s:startswith("---@type") then
			local m = s:match("^%-%-%-@type%s+TypeMarker<([%w_]+)>")
			if m then
				klass(m).marker = true
			end
			reset()

		elseif s:startswith("---@param") then
			local pname, rest = s:sub(10):trim():match("^(%S+)%s*(.*)$")
			local ptype, desc = split_desc(rest or "")
			table.insert(pending.params, { name = pname, type = ptype, desc = desc })

		elseif s:startswith("---@return") then
			local rtype, desc = split_desc(s:sub(11))
			table.insert(pending.returns, { type = rtype, desc = desc })

		elseif s:startswith("---@generic") then
			table.insert(pending.generics, s:sub(12):trim())

		elseif s:startswith("---@usage") then
			pending.in_usage = true

		elseif s:startswith("---@") then
			-- meta, alias, operator: not worth a page entry

		elseif s:startswith("---") then
			if pending.in_usage then
				-- keep the example's own indentation: drop only "--- "
				table.insert(pending.usage, (raw:match("^%s*%-%-%- ?(.*)$") or ""))
				goto continue
			end
			-- blank lines and indentation matter to paragraphs, lists and code blocks
			table.insert(pending.doc, (raw:match("^%s*%-%-%- ?(.-)%s*$")))

		elseif current and (s:match("^local%s+([%w_]+)%s*=%s*{%s*}") or s:match("^([%w_]+)%s*=%s*{%s*}")) then
			locals[s:match("^local%s+([%w_]+)") or s:match("^([%w_]+)")] = current.name

		elseif s:match("^function%s+[%w_]+[:%.][%w_]+%s*%(") then
			local obj, sep, name, arglist = s:match("^function%s+([%w_]+)([:%.])([%w_]+)%s*%(([^)]*)%)")
			local owner = locals[obj] or obj
			local f = { name = name, owner = owner, sep = sep, params = pending.params, returns = pending.returns,
				generics = pending.generics, doc = pending.doc, usage = pending.usage }
			-- some stubs skip ---@param for obvious args; keep the names at least
			if #f.params == 0 and arglist and #arglist:trim() > 0 then
				for a in arglist:gmatch("[^,%s]+") do
					table.insert(f.params, { name = a, type = "any", desc = "" })
				end
			end
			table.insert(klass(owner).funcs, f)
			reset()

		elseif #s == 0 then
			pending.doc = {}
		end
		::continue::
	end

	local out = {}
	for _, name in ipairs(order) do
		table.insert(out, classes[name])
	end
	return out
end

local function render_params(out, params)
	if #params == 0 then
		return
	end
	table.insert(out, "| Parameter | Type | Notes |")
	table.insert(out, "|---|---|---|")
	for _, p in ipairs(params) do
		table.insert(out, string.format("| `%s` | `%s` | %s |", p.name, esc(p.type), esc(p.desc)))
	end
	table.insert(out, "")
end

local function render_stub(stem, title, blurb, classes)
	local page = "lua_" .. stem
	local out = { string.format("@page %s Lua: %s", page, title), "", "@tableofcontents", "" }
	local intro = path.join(common.root(), "docs", "pages", "scripting", "api", stem .. ".md")
	if os.isfile(intro) then
		table.insert(out, io.readfile(intro):trim())
	elseif blurb then
		table.insert(out, blurb)
	end
	table.insert(out, "")
	table.insert(out, string.format("Source: `engine/assets/lua/%s.d.lua`.", stem))

	for _, k in ipairs(classes) do
		if #k.fields > 0 or #k.funcs > 0 or #k.doc > 0 or k.values then
			table.insert(out, "")
			-- @anchor rather than {#id}: doxygen reads "## x {#id}" as a subsection and warns that
			-- there's no section around it
			table.insert(out, string.format("@anchor %s", anchor(page, k.name)))
			table.insert(out, string.format("## %s", k.name))
			table.insert(out, "")
			if #k.base > 0 then
				table.insert(out, string.format("Inherits from **%s**.\n", esc(k.base)))
			end
			if k.marker then
				table.insert(out, string.format("`%s` is also a global type marker, so you can pass it to `searchType`, `getChildren` and `create`.\n", k.name))
			end
			if #k.doc > 0 then
				table.insert(out, table.concat(k.doc, "\n") .. "\n")
			end
			if #k.fields > 0 then
				table.insert(out, "| Field | Type | Notes |")
				table.insert(out, "|---|---|---|")
				for _, p in ipairs(k.fields) do
					table.insert(out, string.format("| `%s` | `%s` | %s |", p.name, esc(p.type), esc(p.desc)))
				end
				table.insert(out, "")
			end
			if k.values and #k.values > 0 then
				table.insert(out, "| Value | Number | Notes |")
				table.insert(out, "|---|---|---|")
				for _, v in ipairs(k.values) do
					table.insert(out, string.format("| `%s.%s` | `%s` | %s |", k.name, v.name, esc(v.value), esc(v.desc)))
				end
				table.insert(out, "")
			end
			for _, f in ipairs(k.funcs) do
				local names = {}
				for _, p in ipairs(f.params) do
					table.insert(names, p.name)
				end
				table.insert(out, string.format("@anchor %s", anchor(page, k.name, f.name)))
				table.insert(out, string.format("### %s%s()", f.sep, f.name))
				table.insert(out, "")
				table.insert(out, "```lua")
				table.insert(out, string.format("%s%s%s(%s)", f.owner, f.sep, f.name, table.concat(names, ", ")))
				table.insert(out, "```")
				table.insert(out, "")
				if #f.doc > 0 then
					table.insert(out, table.concat(f.doc, "\n") .. "\n")
				end
				if f.usage and #f.usage > 0 then
					table.insert(out, "```lua")
					table.join2(out, f.usage)
					table.insert(out, "```")
					table.insert(out, "")
				end
				if #f.generics > 0 then
					table.insert(out, "Generic over `" .. table.concat(f.generics, "`, `") .. "`.\n")
				end
				render_params(out, f.params)
				for _, r in ipairs(f.returns) do
					table.insert(out, string.format("**Returns** `%s`%s\n", esc(r.type), #r.desc > 0 and (": " .. esc(r.desc)) or ""))
				end
			end
		end
	end
	return table.concat(out, "\n") .. "\n"
end

-- ---------------------------------------------------------------------------
-- Part 2: xmake build scripts
-- ---------------------------------------------------------------------------

--- Pulls the documented definitions out of one xmake script.
---
--- A definition is documented when a run of `---` lines sits directly above
--- it. Inside a run, `---@param`, `---@return`, `---@value` and `---@usage`
--- are collected separately; everything else is description. `---@usage`
--- starts a code example that lasts until the next tag or the end of the run.
---@param file string
---@return table { brief, items }
local function parse_xmake(file)
	local text = io.readfile(file)
	local brief = text:match("@brief%s+([^\n]+)")
	local items, doc = {}, nil

	local function fresh()
		return { text = {}, params = {}, returns = {}, values = {}, usage = {} }
	end

	local in_usage = false
	for _, raw in ipairs(common.lines(text)) do
		local s = raw:trim()
		if s:startswith("---") then
			doc = doc or fresh()
			local body = s:sub(4):gsub("^%s", "")
			if body:startswith("@param") then
				in_usage = false
				local name, rest = body:sub(7):trim():match("^(%S+)%s*(.*)$")
				local typ, desc = (rest or ""):match("^(%S+)%s*(.*)$")
				table.insert(doc.params, { name = name, type = typ or "", desc = desc or "" })
			elseif body:startswith("@return") then
				in_usage = false
				local typ, desc = body:sub(8):trim():match("^(%S+)%s*(.*)$")
				table.insert(doc.returns, { type = typ or "", desc = desc or "" })
			elseif body:startswith("@value") then
				in_usage = false
				local name, typ, rest = body:sub(7):trim():match("^(%S+)%s+(%S+)%s*(.*)$")
				table.insert(doc.values, { name = name or "", type = typ or "", desc = rest or "" })
			elseif body:startswith("@usage") then
				in_usage = true
			elseif in_usage then
				table.insert(doc.usage, body)
			else
				table.insert(doc.text, body)
			end
		elseif doc and s:startswith("--") then
			-- a plain -- comment between the doc run and the definition (an
			-- older note the author kept) doesn't end the run
		elseif doc then
			-- the first code line after a doc run says what the run documents
			local kind, name = s:match('^(rule)%s*%(%s*"([^"]+)"')
			if not kind then kind, name = s:match('^(task)%s*%(%s*"([^"]+)"') end
			if not kind then kind, name = s:match('^(target)%s*%(%s*"([^"]+)"') end
			if not kind then kind, name = s:match('^(option)%s*%(%s*"([^"]+)"') end
			if not kind then
				name = s:match("^function%s+([%w_%.:]+)%s*%(")
				kind = name and "function"
				if not name then
					name = s:match("^local%s+function%s+([%w_]+)%s*%(")
					kind = name and "local function"
				end
			end
			if kind and kind ~= "local function" then
				doc.kind, doc.name = kind, name
				doc.signature = s:match("^function%s+(.-%))") or s
				table.insert(items, doc)
			end
			doc, in_usage = nil, false
		end
	end
	return { brief = brief, items = items }
end

-- Sections of the reference, in reading order. Someone writing an extension's
-- xmake.lua needs the rules and helpers. The internal modules and the build
-- scripts matter when you're changing the build, and the docs tooling
-- matters only to people working on these pages.
local XMAKE_GROUPS = {
	{ "Rules and options", function(rel) return rel:find("/xmake/rules/", 1, true) and not rel:find("/modules/", 1, true) end },
	{ "Helpers for your xmake.lua", function(rel) return rel:endswith("/xmake/toast.lua") end },
	{ "Internal modules", function(rel) return rel:find("/xmake/rules/modules/", 1, true) end },
	{ "Documentation tooling", function(rel) return rel:find("/docs/xmake/", 1, true) end },
	{ "Build scripts", function() return true end },
}

local function render_xmake(files)
	local root = common.root()
	local out = {
		"@page xmake_reference xmake rules and helpers",
		"",
		"@tableofcontents",
		"",
		"Everything here is generated from the `---` comments in the build scripts, so it always matches what",
		"`xmake` actually runs. The hand-written guide to building extensions is @ref tools_xmake.",
		"",
	}
	-- bucket each file into the first group that claims it, keeping file order inside a group
	local buckets = {}
	for _, f in ipairs(files) do
		local rel = common.pretty(f):gsub("\\", "/")
		for i, g in ipairs(XMAKE_GROUPS) do
			if g[2](rel) then
				-- files with nothing documented don't make a group appear
				if #parse_xmake(f).items > 0 then
					buckets[i] = buckets[i] or {}
					table.insert(buckets[i], f)
				end
				break
			end
		end
	end
	local ordered = {}
	for i, g in ipairs(XMAKE_GROUPS) do
		if buckets[i] then
			table.insert(ordered, { heading = g[1] })
			table.join2(ordered, buckets[i])
		end
	end

	for _, f in ipairs(ordered) do
		if type(f) == "table" then
			table.insert(out, "## " .. f.heading)
			table.insert(out, "")
			goto continue
		end
		local info = parse_xmake(f)
		if #info.items > 0 then
			local rel = common.pretty(f)
			table.insert(out, string.format("### %s {#%s}", rel, anchor("xmake", rel)))
			table.insert(out, "")
			if info.brief then
				table.insert(out, prose(info.brief) .. "\n")
			end
			for _, it in ipairs(info.items) do
				local title = it.kind == "function" and (it.name .. "()") or string.format('%s("%s")', it.kind, it.name)
				table.insert(out, string.format("#### %s {#%s}", title, anchor("xmake", rel, it.kind, it.name)))
				table.insert(out, "")
				if it.kind == "function" then
					table.insert(out, "```lua")
					table.insert(out, it.signature)
					table.insert(out, "```")
					table.insert(out, "")
				end
				if #it.text > 0 then
					-- keep the author's paragraph breaks: an empty --- line separates paragraphs
					local paras, cur = {}, {}
					for _, l in ipairs(it.text) do
						if #l:trim() == 0 then
							if #cur > 0 then
								table.insert(paras, table.concat(cur, " "))
								cur = {}
							end
						else
							table.insert(cur, l)
						end
					end
					if #cur > 0 then
						table.insert(paras, table.concat(cur, " "))
					end
					table.insert(out, prose(table.concat(paras, "\n\n")) .. "\n")
				end
				if #it.values > 0 then
					table.insert(out, "| Value | Type | What it does |")
					table.insert(out, "|---|---|---|")
					for _, v in ipairs(it.values) do
						table.insert(out, string.format("| `%s` | `%s` | %s |", v.name, esc(v.type), esc(v.desc)))
					end
					table.insert(out, "")
				end
				render_params(out, it.params)
				for _, r in ipairs(it.returns) do
					table.insert(out, string.format("**Returns** `%s`%s\n", esc(r.type), #r.desc > 0 and (": " .. esc(r.desc)) or ""))
				end
				if #it.usage > 0 then
					table.insert(out, "```lua")
					table.join2(out, it.usage)
					table.insert(out, "```")
					table.insert(out, "")
				end
			end
		end
		::continue::
	end
	return table.concat(out, "\n") .. "\n"
end

---@param args string[] { outdir }
function main(args, opt)
	local root = common.root()
	local outdir = (args and args[1]) or path.join(common.outdir(), "generated")
	os.mkdir(outdir)

	-- stubs, in the PAGES order first
	local lua_dir = path.join(root, "engine", "assets", "lua")
	local stems, known = {}, {}
	for _, p in ipairs(PAGES) do
		known[p[1]] = p
		if os.isfile(path.join(lua_dir, p[1] .. ".d.lua")) then
			table.insert(stems, p[1])
		end
	end
	local extra = {}
	for _, f in ipairs(os.files(path.join(lua_dir, "*.d.lua"))) do
		local stem = path.filename(f):gsub("%.d%.lua$", "")
		if not known[stem] then
			table.insert(extra, stem)
		end
	end
	table.sort(extra)
	table.join2(stems, extra)

	local index = { "@page lua_api Lua API reference", "",
		"These pages are generated from the annotation stubs the engine ships for the Lua language server, "
			.. "so they always match what your editor's autocomplete shows. The prose around them lives in "
			.. "`docs/pages/scripting/api/`.", "" }
	for _, stem in ipairs(stems) do
		local p = known[stem] or { stem, stem:gsub("_", " "), nil }
		local classes = parse_stub(path.join(lua_dir, stem .. ".d.lua"))
		io.writefile(path.join(outdir, "lua_" .. stem .. ".md"), render_stub(stem, p[2], p[3], classes))
		table.insert(index, string.format("- @subpage lua_%s%s", stem, p[3] and (". " .. p[3]) or ""))
	end
	io.writefile(path.join(outdir, "lua_api.md"), table.concat(index, "\n") .. "\n")

	-- xmake scripts from both repos
	local scripts = common.collect(root, { "xmake.lua", "xmake/**.lua", "engine/xmake.lua", "player/xmake.lua", "tools/**/xmake.lua", "tools/xmake.lua", "docs/xmake/**.lua" })
	local editor = os.getenv("TOAST_EDITOR_DIR") or path.join(path.directory(root), "toast-editor")
	if os.isfile(path.join(editor, "xmake.lua")) then
		table.insert(scripts, path.join(editor, "xmake.lua"))
	end
	io.writefile(path.join(outdir, "xmake_reference.md"), render_xmake(scripts))

	print(string.format("   wrote %d Lua pages and the xmake reference to %s", #stems, outdir))
end

--[[
 * @file comment_only.lua
 * @brief `xmake docs comment-only`: prove a documentation change only touched comments.
 *
 *     xmake docs comment-only --ref=origin/dev [paths...]
 *     xmake docs comment-only --baseline=/some/snapshot [paths...]
 *
 * Run it from the root of the repo you're checking. For every C, C++, C# and
 * Lua source that differs from the baseline, both versions are reduced to a
 * token stream with comments removed, whitespace collapsed, and string
 * literals kept exactly. If the streams differ, something other than a
 * comment changed, and the command fails and prints where.
]]

local EXTS = { [".h"] = "c", [".hpp"] = "c", [".inl"] = "c", [".cpp"] = "c", [".cc"] = "c", [".c"] = "c", [".cs"] = "c", [".lua"] = "lua" }

--- Reduces source text to tokens, dropping comments and whitespace.
---
--- This is a single left-to-right scan with a tiny state machine rather than a
--- set of gsubs, because comment markers inside string literals ("http://")
--- and string quotes inside comments ("don't") both have to be ignored, and
--- only a scanner that knows which of the two it's in gets that right.
---@param src string
---@param lang "c"|"lua"
---@return string[]
function tokens(src, lang)
	local out, cur = {}, {}
	local i, n = 1, #src

	local function flush()
		if #cur > 0 then
			table.insert(out, table.concat(cur))
			cur = {}
		end
	end

	while i <= n do
		local c = src:sub(i, i)
		local two = src:sub(i, i + 1)

		-- 1. comments: skip to their end and emit nothing
		if lang == "c" and two == "//" then
			flush()
			i = (src:find("\n", i, true) or n + 1)
		elseif lang == "c" and two == "/*" then
			flush()
			local stop = src:find("*/", i + 2, true)
			i = stop and stop + 2 or n + 1
		elseif lang == "lua" and two == "--" then
			flush()
			-- long comment --[[ ]] or --[==[ ]==], otherwise to end of line
			local eq = src:match("^%[(=*)%[", i + 2)
			if eq then
				local stop = src:find("]" .. eq .. "]", i + 4 + #eq, true)
				i = stop and stop + #eq + 2 or n + 1
			else
				i = (src:find("\n", i, true) or n + 1)
			end

		-- 2. long strings: C++ raw strings R"delim(...)delim" and Lua [[...]] / [==[...]==]
		elseif lang == "c" and two == 'R"' then
			flush()
			local open = src:find("(", i, true)
			local delim = src:sub(i + 2, open - 1)
			local stop = src:find(")" .. delim .. '"', open, true)
			local stop_end = stop and stop + #delim + 1 or n
			table.insert(out, src:sub(i, stop_end))
			i = stop_end + 1
		elseif lang == "lua" and src:match("^%[=*%[", i) then
			flush()
			local eq = src:match("^%[(=*)%[", i)
			local stop = src:find("]" .. eq .. "]", i, true)
			local stop_end = stop and stop + #eq + 1 or n
			table.insert(out, src:sub(i, stop_end))
			i = stop_end + 1

		-- 3. ordinary strings and chars, plus C#'s @"verbatim" and $"interpolated"
		elseif c == '"' or c == "'" or (lang == "c" and (two == '@"' or two == '$"')) then
			flush()
			local start = i
			local verbatim = c == "@"
			if c == "@" or c == "$" then
				i = i + 1
			end
			local q = src:sub(i, i)
			i = i + 1
			while i <= n do
				local ch = src:sub(i, i)
				if not verbatim and ch == "\\" then
					i = i + 2
				elseif ch == q then
					-- in a verbatim string "" is an escaped quote, not the end
					if verbatim and src:sub(i + 1, i + 1) == q then
						i = i + 2
					else
						i = i + 1
						break
					end
				else
					i = i + 1
				end
			end
			table.insert(out, src:sub(start, i - 1))

		-- 4. whitespace separates tokens but is never itself a token
		elseif c:match("%s") then
			flush()
			i = i + 1

		-- 5. identifiers and numbers accumulate; any other character stands alone
		elseif c:match("[%w_]") then
			table.insert(cur, c)
			i = i + 1
		else
			flush()
			table.insert(out, c)
			i = i + 1
		end
	end
	flush()
	return out
end

--- First index where two token lists differ, or nil when they're equal.
local function first_difference(a, b)
	for k = 1, math.max(#a, #b) do
		if a[k] ~= b[k] then
			return k
		end
	end
	return nil
end

local function context(list, k)
	local from, to = math.max(1, k - 6), math.min(#list, k + 6)
	return table.concat(list, " ", from, to)
end

---@param args string[] paths to check (default: every source in the repo)
---@param opt table { ref, baseline }
---@return integer number of files with code changes
function main(args, opt)
	if not opt.ref and not opt.baseline then
		raise("comment-only needs --ref=<git ref> or --baseline=<folder>")
	end
	local repo = os.workingdir()

	local files = {}
	if args and #args > 0 then
		for _, a in ipairs(args) do
			if os.isdir(path.absolute(a, repo)) then
				table.join2(files, os.files(path.join(path.absolute(a, repo), "**")))
			else
				table.insert(files, path.absolute(a, os.workingdir()))
			end
		end
	else
		files = os.files(path.join(repo, "**"))
	end

	local checked, bad = 0, 0
	for _, f in ipairs(files) do
		local rel = path.relative(f, repo):gsub("\\", "/")
		local lang = EXTS[path.extension(f):lower()]
		local skipped = rel:find("build/", 1, true) == 1 or rel:find("/obj/", 1, true) or rel:find("/bin/", 1, true)
			or rel:startswith(".xmake/") or rel:startswith(".git/")
		if lang and not skipped then
			local old
			if opt.ref then
				old = try { function()
					return os.iorunv("git", { "show", opt.ref .. ":" .. rel }, { curdir = repo })
				end }
			else
				local base = path.join(opt.baseline, rel)
				old = os.isfile(base) and io.readfile(base) or nil
			end
			local new = io.readfile(f)
			-- new files and unchanged files have nothing to prove
			if old and old ~= new then
				checked = checked + 1
				local a, b = tokens(old, lang), tokens(new, lang)
				local k = first_difference(a, b)
				if k then
					bad = bad + 1
					print(string.format("%s: code changed, not just comments", rel))
					print("    before: " .. context(a, k))
					print("    after:  " .. context(b, k))
				end
			end
		end
	end
	print(string.format("   comment-only check: %d changed files, %d with code changes", checked, bad))
	return bad
end

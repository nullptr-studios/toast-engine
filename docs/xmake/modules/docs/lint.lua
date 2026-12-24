--[[
 * @file lint.lua
 * @brief `xmake docs lint`: catches the habits that make technical writing read like boilerplate.
 *
 * It's not a grammar checker, and a clean run doesn't mean a page is good. It
 * just means the obvious tells are gone. See docs/STYLE.md for the reasoning
 * behind each rule.
 *
 *     xmake docs lint                       pages, READMEs, code comments
 *     xmake docs lint docs/pages/x.md       just these files
 *     xmake docs lint --stats               print per-page metrics too
 *
 * To silence a single line on purpose (say, a page that quotes a banned
 * phrase as an example), put `lint-ok` somewhere on it, usually in a comment.
]]

import("docs.common", { rootdir = path.join(os.scriptdir(), "..") })

--- Phrases that almost never survive an editor. Matched case-insensitively,
--- and only as whole words, so "unrobust" or "elevated_count" don't trip it.
local BANNED = {
	"delve", "delves", "delving",
	"leverage", "leverages", "leveraging",
	"seamless", "seamlessly",
	"robust",
	"powerful",
	"comprehensive",
	"cutting-edge", "cutting edge",
	"state-of-the-art",
	"game-changer", "game changer",
	"unlock", "unlocks", "unlocking",
	"elevate", "elevates",
	"streamline", "streamlines", "streamlined",
	"empower", "empowers", "empowering",
	"harness the power",
	"it's important to note", "it is important to note",
	"it's worth noting", "it is worth noting",
	"in conclusion", "in summary", "to summarize",
	"let's dive in", "let's dive", "dive into", "dive deep",
	"in today's",
	"navigate the complexities",
	"a testament to",
	"plays a crucial role", "plays a vital role", "plays a key role",
	"crucial", "pivotal", "vibrant", "tapestry", "realm", "embark", "journey",
	"whether you're a", "whether you are a",
	"look no further", "without further ado",
	"here's what you'll learn", "what you'll learn",
	"by the end of this", "by the end of the",
	"this guide will", "this page will", "this tutorial will",
	"in this guide, we will", "in this article",
	"best practices", "key features", "key takeaways",
	"rest assured",
	"effortlessly", "effortless",
	"meticulous", "meticulously",
	"intricate", "intricacies",
	"myriad", "plethora",
	"utilize", "utilizes", "utilizing", "utilization",
	"facilitate", "facilitates",
	"ensure that", "ensures that",
	"boasts", "showcase", "showcases",
	"foster", "paramount", "holistic", "synergy",
	"a wide range of", "a wide variety of",
	"happy coding", "great question", "simply put", "at its core",
}

--- We write US English, in the docs and in the code. Whole words, like BANNED.
local US_SPELLING = {
	metre = "meter", metres = "meters", centimetre = "centimeter", centimetres = "centimeters",
	millimetre = "millimeter", millimetres = "millimeters", kilometre = "kilometer", kilometres = "kilometers",
	colour = "color", colours = "colors", coloured = "colored", colouring = "coloring",
	behaviour = "behavior", behaviours = "behaviors", grey = "gray", greyed = "grayed",
	centre = "center", centres = "centers", centred = "centered",
	normalise = "normalize", normalised = "normalized", serialise = "serialize", serialised = "serialized",
	initialise = "initialize", initialised = "initialized", favourite = "favorite", neighbour = "neighbor",
}

--- Sentence starters that read as filler connective tissue.
local BAD_OPENERS = {
	"furthermore", "moreover", "additionally", "in addition", "ultimately", "overall,", "notably",
	"importantly", "essentially", "basically", "great,", "now that we", "next, we'll", "first and foremost",
}

--- Openers we never count as "repeated": every language starts sentences with these.
local COMMON_OPENERS = {
	the = true, a = true, an = true, it = true, this = true, you = true, we = true, ["if"] = true,
	["for"] = true, ["in"] = true, to = true, when = true, each = true, every = true, on = true,
}

local PAGE_GLOBS = { "docs/pages/**.md", "docs/pages/**.dox", "README.md", "docs/STYLE.md" }
local COMMENT_GLOBS = {
	"engine/src/**.hpp", "engine/src/**.cpp", "engine/src/**.inl", "engine/src/**.h",
	"tools/**.hpp", "tools/**.cpp", "tools/**.cs", "player/src/**.cpp", "player/src/**.hpp",
	"xmake/**.lua", "docs/xmake/**.lua", "engine/assets/lua/node.d.lua", "engine/assets/lua/signal.d.lua",
	"engine/assets/lua/math.d.lua", "engine/assets/lua/toast.d.lua",
}
local EDITOR_PAGE_GLOBS = { "README.md" }
local EDITOR_COMMENT_GLOBS = { "src/**.hpp", "src/**.cpp", "app/**.cs" }

local EXTENSION_COMMENT_GLOBS = { "src/**.hpp", "src/**.cpp", "editor/**.cs", "assets/lua/*.d.lua" }

local CODE_START = { "```", "~~~", "@code", "\\code", "@dot", "@mermaid", "\\mermaid", "@htmlonly", "@verbatim", "@startuml" }
local CODE_END = { "```", "~~~", "@endcode", "\\endcode", "@enddot", "@endmermaid", "\\endmermaid", "@endhtmlonly", "@endverbatim", "@enduml" }

local function starts_any(s, list)
	for _, p in ipairs(list) do
		if s:startswith(p) then
			return true
		end
	end
	return false
end

--- Strips inline code and Markdown link targets, which never count as prose.
local function scrub(line)
	return (line:gsub("`[^`]*`", ""):gsub("%]%([^)]*%)", "]"))
end

--- Lines of a page that are prose: outside fences and code/diagram blocks.
---@param text string
---@return table[] list of { n = line number, s = text }
local function prose_lines(text)
	local out, fence, block = {}, false, false
	for n, line in ipairs(common.lines(text)) do
		local s = line:trim()
		-- Markdown fences toggle; doxygen blocks have explicit start/end commands.
		-- Track them separately because a fence can sit inside an @htmlonly and vice versa.
		if s:startswith("```") or s:startswith("~~~") then
			fence = not fence
		elseif not fence and starts_any(s, CODE_START) then
			block = true
		elseif not fence and starts_any(s, CODE_END) then
			block = false
		elseif not fence and not block and not line:find("lint-ok", 1, true) then
			table.insert(out, { n = n, s = scrub(line) })
		end
	end
	return out
end

--- Doc-comment and line-comment text from C++, C# and Lua sources.
---@param text string
---@param lua boolean whether the file is Lua (uses -- comments)
---@return table[]
local function comment_lines(text, lua)
	local out, in_block, in_code = {}, false, false
	for n, line in ipairs(common.lines(text)) do
		local s, body = line:trim(), nil
		if lua then
			-- Lua: block comments --[[ ... ]] and runs of -- lines
			if in_block then
				local stop = s:find("]]", 1, true)
				body = stop and s:sub(1, stop - 1) or s
				in_block = not stop
				body = body:gsub("^%*%s?", "")
			elseif s:startswith("--[[") then
				body = s:sub(5)
				in_block = not body:find("]]", 1, true)
			elseif s:startswith("--") then
				body = s:gsub("^%-+@?%a*%s?", "")
			end
		else
			if in_block then
				local stop = s:find("*/", 1, true)
				body = (stop and s:sub(1, stop - 1) or s):gsub("^%*+%s?", "")
				in_block = not stop
			elseif s:startswith("/*") then
				body = s:sub(3):gsub("^[*!]", "")
				local stop = body:find("*/", 1, true)
				if stop then
					body = body:sub(1, stop - 1)
				else
					in_block = true
				end
			else
				local c = s:find("//", 1, true)
				if c then
					body = s:sub(c + 2):gsub("^[/!<]+", "")
				end
			end
		end
		if body then
			local b = body:trim()
			if b:match("^[@\\]code") or b:match("^[@\\]verbatim") or b:match("^[@\\]dot") or b:match("^[@\\]mermaid") then
				in_code = true
			elseif b:match("^[@\\]end") then
				in_code = false
			elseif not in_code and not line:find("lint-ok", 1, true) then
				table.insert(out, { n = n, s = scrub(body) })
			end
		end
	end
	return out
end

--- True when `phrase` occurs in `low` as a whole word (or words).
local function has_phrase(low, phrase)
	local from = 1
	while true do
		local i, j = low:find(phrase, from, true)
		if not i then
			return false
		end
		local before = i > 1 and low:sub(i - 1, i - 1) or " "
		local after = j < #low and low:sub(j + 1, j + 1) or " "
		if not before:match("[%w_%-]") and not after:match("[%w_%-]") then
			return true
		end
		from = i + 1
	end
end

--- Splits prose into sentences on . ! ? followed by whitespace.
local function sentences(text)
	local out = {}
	for s in (text .. " "):gmatch("(.-[%.!?])%s+") do
		s = s:trim()
		local words = 0
		for _ in s:gmatch("%S+") do
			words = words + 1
		end
		if words > 2 then
			table.insert(out, s)
		end
	end
	return out
end

local function word_count(s)
	local n = 0
	for _ in s:gmatch("%a[%a'%-]*") do
		n = n + 1
	end
	return n
end

--- Line-level checks shared by pages and comments.
local function check_lines(file, lines, is_page, findings)
	local function flag(n, msg)
		table.insert(findings, string.format("%s:%d: %s", common.pretty(file), n, msg))
	end
	for _, l in ipairs(lines) do
		local low = l.s:lower()
		for _, phrase in ipairs(BANNED) do
			if has_phrase(low, phrase) then
				flag(l.n, string.format('banned phrase "%s"', phrase))
			end
		end
		for word in low:gmatch("%a+") do
			if US_SPELLING[word] then
				flag(l.n, string.format('"%s": we write "%s"', word, US_SPELLING[word]))
			end
		end
		-- The product is "Toast Engine". A capitalized word after it is another product (Toast Input) and
		-- the end of the line may be a wrapped name; `Toast` in backticks is code and was scrubbed already
		for before, after in (" " .. l.s .. " "):gmatch("([^%w_:%.])Toast([^%w_:].)") do
			if not after:match("^%s%u") and not after:match("^%s$") and before ~= "/" then
				flag(l.n, 'say "Toast Engine", not just "Toast"')
			end
		end
		-- check each sentence opener, not just the line start: "Fine. Moreover, ..." still counts (lint-ok)
		for s in (low .. " "):gmatch("([^%.!?]+[%.!?]?)%s") do
			local t = s:gsub("^[%s%-%*%d%.>]+", "")
			for _, op in ipairs(BAD_OPENERS) do
				if t:startswith(op) then
					flag(l.n, string.format('filler opener "%s"', op))
				end
			end
		end
		if is_page and l.s:match("^%s*#+%s") and l.s:find("[\240-\244]") then
			flag(l.n, "emoji in heading")
		end
		local _, bangs = l.s:gsub("!", "")
		if bangs > 1 and not l.s:trim():match("^[<!|]") then
			flag(l.n, "more than one exclamation mark")
		end
	end
end

--- Whole-page checks: rhythm and structure, the tells a phrase list can't see.
local function page_metrics(file, lines, findings, stats)
	local function flag(msg)
		table.insert(findings, string.format("%s:1: %s", common.pretty(file), msg))
	end

	local all = {}
	for _, l in ipairs(lines) do
		table.insert(all, l.s)
	end
	local text = table.concat(all, "\n")
	local nwords = math.max(word_count(text), 1)

	-- em dashes: one per ~400 words is fine, a habit isn't
	local _, dashes = text:gsub("\226\128\148", "")
	local _, ddash = text:gsub("%s%-%-%s", "")
	dashes = dashes + ddash
	local allowed = math.max(1, nwords // 400)
	if dashes > allowed then
		flag(string.format("%d em dashes in %d words (cap is %d); use commas, colons, parentheses or two sentences", dashes, nwords, allowed))
	end

	-- separate real prose lines from list items, ignoring tables, headings and directives
	local body, bullets, bold, paragraphs = {}, 0, 0, {}
	for _, s in ipairs(all) do
		local t = s:trim()
		if #t > 0 and not t:match("^[@\\|<#]") then
			table.insert(body, s)
			if t:match("^[%-%*%+]%s") or t:match("^%d+%.%s") then
				bullets = bullets + 1
				if t:match("^[%-%*%+%d%.]+%s+%*%*[^*]+%*%*%s*[:%-]") or t:match("^[%-%*%+%d%.]+%s+%*%*[^*]+%*%*%s*\226\128\148") then
					bold = bold + 1
				end
			else
				table.insert(paragraphs, s)
			end
		end
	end
	if #body > 25 and bullets / #body > 0.55 then
		flag(string.format("%d/%d prose lines are list items; write more of it as paragraphs", bullets, #body))
	end
	if bold >= 5 and bold / math.max(bullets, 1) > 0.5 then
		flag(string.format("%d bullets start with a bold label; that pattern reads as generated", bold))
	end

	-- sentence rhythm: a coefficient of variation under 0.35 means every
	-- sentence is about the same length, which is the single most reliable
	-- tell of machine-written prose we've found
	local prose = table.concat(paragraphs, " ")
	local sents = sentences(prose)
	stats.words, stats.sentences = nwords, #sents
	if #sents >= 15 then
		local sum, sq = 0, 0
		for _, s in ipairs(sents) do
			local w = word_count(s)
			sum = sum + w
			sq = sq + w * w
		end
		local mean = sum / #sents
		local sd = math.sqrt(math.max(sq / #sents - mean * mean, 0))
		stats.mean, stats.stdev = mean, sd
		if sd / mean < 0.35 then
			flag(string.format("sentence lengths are too even (mean %.0f, stdev %.1f); mix short and long", mean, sd))
		end
	end

	-- the same opener over and over ("Then ... Then ... Then ...")
	local openers = {}
	for _, s in ipairs(sents) do
		local first = (s:match("^(%S+)") or ""):lower():gsub(",$", "")
		-- keys are prefixed: xmake's pairs() calls a `pairs` field when the table has one,
		-- so a sentence starting with "Pairs" would otherwise crash the lint
		if not COMMON_OPENERS[first] then
			openers["w:" .. first] = (openers["w:" .. first] or 0) + 1
		end
	end
	for key, c in pairs(openers) do
		local w = key:sub(3)
		if c >= 6 and c / math.max(#sents, 1) > 0.12 then
			flag(string.format('%d sentences start with "%s"', c, w))
		end
	end

	-- "X, Y and Z" everywhere: not everything comes in threes
	local triplets = 0
	for _ in prose:gmatch("%w+, [%w ]-,? and %w+") do
		triplets = triplets + 1
	end
	if nwords > 300 and triplets / (nwords / 1000) > 7 then
		flag(string.format("%d 'X, Y and Z' lists in %d words; not everything comes in threes", triplets, nwords))
	end
end

---@param args string[] files to check (default: everything)
---@param opt table { stats }
---@return integer number of findings
--- Finds labels Mermaid can't read. Doxygen copies the diagrams through as they are, so nothing
--- else notices until the page shows "Syntax error in text".
---@param file string
---@param text string whole page
---@param findings string[] receives one line per problem
local function check_diagrams(file, text, findings)
	local kind, n = nil, 0
	for line in (text:gsub("\r", "") .. "\n"):gmatch("(.-)\n") do
		n = n + 1
		local function flag(msg)
			table.insert(findings, string.format("%s:%d: diagram: %s", common.pretty(file), n, msg))
		end
		if line:find('<pre class="mermaid">', 1, true) and not line:find("`", 1, true) then
			kind = ""
		elseif line:find("</pre>", 1, true) then
			kind = nil
		elseif kind == "" then
			kind = line:trim():match("^%a+") or ""
		elseif kind then
			local bare = line:gsub("<br%s*/?>", "")
			if bare:find("<[%a/]") or line:gsub("&lt;&lt;%a+", ""):find("&lt;%a") then
				flag("write < and > in a label as #lt; and #gt;")
			end
			-- entities such as #lt; and &amp; end in a semicolon too
			local plain = bare:gsub("[#&]%w+;", "")
			if kind == "sequenceDiagram" and plain:find(";", 1, true) then
				flag("a semicolon ends the message, use a comma")
			end
			local label = kind == "stateDiagram" and plain:match("%-%->[^:]*:(.*)$")
			if label and label:find(":", 1, true) then
				flag("a state label can't have a second colon")
			end
		end
	end
end

function main(args, opt)
	local root = common.root()
	local pages, sources = {}, {}
	if args and #args > 0 then
		-- folders expand to every file the lint understands inside them
		local files = {}
		for _, a in ipairs(args) do
			local f = path.absolute(a, os.workingdir())
			if os.isdir(f) then
				for _, ext in ipairs({ "md", "dox", "hpp", "cpp", "inl", "h", "cs", "lua" }) do
					table.join2(files, os.files(path.join(f, "**." .. ext)))
				end
			else
				table.insert(files, f)
			end
		end
		for _, f in ipairs(files) do
			if f:endswith(".md") or f:endswith(".dox") then
				table.insert(pages, f)
			else
				table.insert(sources, f)
			end
		end
	else
		pages = common.collect(root, PAGE_GLOBS)
		sources = common.collect(root, COMMENT_GLOBS)
		local editor = os.getenv("TOAST_EDITOR_DIR") or path.join(path.directory(root), "toast-editor")
		if os.isdir(editor) then
			table.join2(pages, common.collect(editor, EDITOR_PAGE_GLOBS))
			table.join2(sources, common.collect(editor, EDITOR_COMMENT_GLOBS))
		end
		for _, dir in ipairs((common.extensions())) do
			table.join2(sources, common.collect(dir, EXTENSION_COMMENT_GLOBS))
		end
	end

	local findings = {}
	for _, f in ipairs(pages) do
		local text = io.readfile(f)
		check_diagrams(f, text, findings)
		local lines = prose_lines(text)
		check_lines(f, lines, true, findings)
		if path.filename(f) ~= "STYLE.md" then
			local stats = {}
			page_metrics(f, lines, findings, stats)
			if opt.stats then
				print(string.format("%s: %d words, %d sentences, mean %.1f, stdev %.1f",
					common.pretty(f), stats.words or 0, stats.sentences or 0, stats.mean or 0, stats.stdev or 0))
			end
		end
	end
	for _, f in ipairs(sources) do
		check_lines(f, comment_lines(io.readfile(f), f:endswith(".lua")), false, findings)
	end

	for _, line in ipairs(findings) do
		print(line)
	end
	print(string.format("   prose lint: %d pages, %d source files, %d findings", #pages, #sources, #findings))
	return #findings
end

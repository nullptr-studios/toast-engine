--[[
 * @file attributes.lua
 * @brief `xmake docs attributes`: put the engine's custom C++ attributes on the built pages as badges.
 *
 * Doxygen shows `nodiscard` and `noexcept` as badges, but silently drops
 * attributes it doesn't know, like `Reflect` or `Unit("m")`. This reads them
 * from the C++ sources and adds them next to doxygen's own badges in three
 * places: the title of a class page, the signature of a member, and the
 * "List of all members" tables.
 *
 * Doxygen's XML output is the link between the two sides. It has the file,
 * line and name of every symbol, and an id that says which page and anchor
 * the symbol is documented at.
 *
 * It runs as part of `xmake docs build`. Running it again on the same site
 * changes nothing.
]]

import("docs.common", { rootdir = path.join(os.scriptdir(), "..") })

-- doxygen handles the ones worth showing by itself
local STANDARD = {
	assume = true, carries_dependency = true, deprecated = true, fallthrough = true, indeterminate = true,
	likely = true, maybe_unused = true, no_unique_address = true, nodiscard = true, noreturn = true, unlikely = true,
}

-- keywords followed by parentheses that don't start a parameter list
local PAREN_KEYWORDS = { alignas = true, decltype = true, explicit = true, noexcept = true, requires = true, __declspec = true }

-- lines toast.public_headers puts above a header it copies into include/
local GENERATED_LINES = 5

--- Replaces everything but the line breaks with spaces, so offsets and line numbers stay the same.
local function blank(s)
	return (s:gsub("[^\r\n]", " "))
end

--- End offset of the comment, string or character literal that starts at s, or nil if none does.
local function literal_end(text, s)
	local c = text:sub(s, s)
	if c == "/" then
		local kind = text:sub(s + 1, s + 1)
		if kind == "/" then
			return (text:find("\n", s, true) or #text + 1) - 1
		elseif kind == "*" then
			local _, e = text:find("*/", s + 2, true)
			return e or #text
		end
		return nil
	end

	local word = text:sub(math.max(1, s - 32), s - 1):match("[%w_']+$") or ""
	if c == "'" and word:match("^%d") then
		return nil -- digit separator, as in 1'000
	end
	if c == '"' and (word == "R" or word == "LR" or word == "uR" or word == "UR" or word == "u8R") then
		local delimiter = text:match('^"([^%s()\\]*)%(', s)
		if delimiter then
			local _, e = text:find(")" .. delimiter .. '"', s, true)
			return e or #text
		end
	end
	local i = s + 1
	while true do
		local e = text:find("[\\\n" .. c .. "]", i)
		if not e then
			return #text
		elseif text:sub(e, e) == "\\" then
			i = e + 2
		else
			return e
		end
	end
end

--- Blanks comments, literals and preprocessor lines. The result is as long as the input.
local function mask(text)
	local out, from, i = {}, 1, 1
	while true do
		local s = text:find("[/\"']", i)
		if not s then
			break
		end
		local e = literal_end(text, s)
		if e then
			table.insert(out, text:sub(from, s - 1))
			table.insert(out, blank(text:sub(s, e)))
			from = e + 1
		end
		i = (e or s) + 1
	end
	table.insert(out, text:sub(from))

	local continued = false
	return (table.concat(out):gsub("[^\n]+", function(line)
		local directive = continued or line:match("^%s*#") ~= nil
		continued = directive and line:match("\\%s*$") ~= nil
		return directive and blank(line) or nil
	end))
end

--- Splits source[from, to] at the commas that aren't inside brackets.
---@return table[] list of { from, to } offsets
local function split_commas(masked, from, to)
	local parts, depth, start = {}, 0, from
	for i = from, to do
		local c = masked:sub(i, i)
		if c == "(" or c == "[" or c == "{" then
			depth = depth + 1
		elseif c == ")" or c == "]" or c == "}" then
			depth = depth - 1
		elseif c == "," and depth == 0 then
			table.insert(parts, { start, i - 1 })
			start = i + 1
		end
	end
	table.insert(parts, { start, to })
	return parts
end

--- Adds the custom attributes of one `[[...]]` list to labels, as they're written in the source.
---
--- `ToastAsset(Extension(".tnote"), Name("Note"))` is a single attribute, but as
--- one badge it would be wider than the page, so its options get a badge each.
local function read_labels(text, masked, from, to, labels)
	for _, part in ipairs(split_commas(masked, from, to)) do
		local label = text:sub(part[1], part[2]):gsub("%s+", " "):trim()
		local name = masked:sub(part[1], part[2]):match("^%s*([%w_:]+)")
		if name and not STANDARD[name] and not name:find("::", 1, true) then
			local open = masked:find("(", part[1], true)
			local close = open and open < part[2] and masked:match("^%b()()", open)
			if close and masked:sub(open + 1, close - 2):find("(", 1, true) then
				table.insert(labels, name)
				for _, option in ipairs(split_commas(masked, open + 1, close - 2)) do
					table.insert(labels, (text:sub(option[1], option[2]):gsub("%s+", " "):trim()))
				end
			else
				table.insert(labels, label)
			end
		end
	end
end

--- Reads the declaration an attribute list belongs to, starting at the list itself.
---@return integer stop where the scan ended
---@return string? name declared name, nil when it isn't a class or member (a parameter, say)
---@return string[] labels custom attributes
local function read_declaration(text, masked, start)
	local labels, name = {}, nil
	local i = start
	while i <= #masked do
		local c = masked:sub(i, i)
		if masked:sub(i, i + 1) == "[[" then
			local after = masked:match("^%b[]()", i)
			if not after then
				return i + 2, nil, labels
			end
			read_labels(text, masked, i + 2, after - 3, labels)
			i = after
		elseif c:match("[%a_]") then
			local word, after = masked:match("^([%w_]+)()", i)
			if PAREN_KEYWORDS[word] then
				i = masked:match("^%s*%b()()", after) or after
			elseif word == "operator" then
				return after, word, labels
			else
				if word ~= "final" then
					name = word
				end
				i = after
			end
		elseif c == "<" then
			i = masked:match("^%b<>()", i) or i + 1
		elseif masked:sub(i, i + 1) == "::" then
			i = i + 2
		elseif c == ")" or c == "}" then
			return i, nil, labels
		elseif c:match("[%[({;=:,]") then
			-- a parameter ends in a comma too, and only what follows tells it from `int a, b;`
			local close = c == "," and masked:match("()[;{})]", i)
			if close and masked:sub(close, close):match("[})]") then
				return i, nil, labels
			end
			-- the attribute can come after the name: `int x [[Reflect]];`
			return i, name or masked:sub(1, start - 1):match("([%w_]+)%s*$"), labels
		else
			i = i + 1
		end
	end
	return i, nil, labels
end

--- Finds every declaration with custom attributes in a C++ source.
---@param text string
---@return table[] list of { name, is_class, first, last, labels }; first and last are line numbers
local function scan(text)
	local found = {}
	local masked = mask(text)
	local line, counted = 1, 1
	local function line_at(offset)
		-- an attribute on a parameter asks for a line before the last one
		local _, n = masked:sub(math.min(counted, offset), math.max(counted, offset) - 1):gsub("\n", "")
		line, counted = line + (offset < counted and -n or n), offset
		return line
	end

	local i = 1
	while true do
		local s = masked:find("[[", i, true)
		if not s then
			return found
		end
		local stop, name, labels = read_declaration(text, masked, s)
		if #labels > 0 then
			-- the declaration can start before the attribute: `class TOAST_API [[ToastNode]] Volume`
			local before = masked:sub(math.max(1, s - 500), s - 1):match("[^;{}]*$")
			local first = line_at(s - #before)
			local words = " " .. before:gsub("%b<>", " "):gsub("[^%w_]", " ") .. " "
			table.insert(found, {
				name = name,
				is_class = not words:find(" enum ", 1, true) and (words:find(" class ", 1, true)
					or words:find(" struct ", 1, true) or words:find(" union ", 1, true)) ~= nil,
				first = first,
				last = line_at(stop),
				labels = labels,
			})
		end
		i = math.max(stop, s + 2)
	end
end

local function unescape(s)
	return (s:gsub("&lt;", "<"):gsub("&gt;", ">"):gsub("&quot;", '"'):gsub("&apos;", "'"):gsub("&amp;", "&"))
end

local function escape(s)
	return (s:gsub("&", "&amp;"):gsub("<", "&lt;"):gsub(">", "&gt;"):gsub('"', "&quot;"))
end

--- Reads one attribute out of an XML tag.
local function xml_attribute(tag, name)
	local value = tag:match("%s" .. name .. '="([^"]*)"')
	return value and unescape(value)
end

--- Calls visit(file, line, name, is_class, id, kind) for every class and member in doxygen's XML.
local function each_symbol(dir, visit)
	local function report(block, name, is_class, id, kind)
		-- the symbol's own location is the last one in its block. Without the ^, a block
		-- that has none would be searched again from every offset
		local location = block:match("^.*(<location [^>]*>)")
		if not location then
			return
		end
		visit(xml_attribute(location, "file"), tonumber(xml_attribute(location, "line")), name, is_class, id, kind)
		local declared = xml_attribute(location, "declfile")
		if declared then
			visit(declared, tonumber(xml_attribute(location, "declline")), name, is_class, id, kind)
		end
	end

	for _, file in ipairs(os.files(path.join(dir, "*.xml"))) do
		local xml = io.readfile(file)
		local id, kind = xml:match('<compounddef id="([^"]*)" kind="([^"]*)"')
		if kind == "class" or kind == "struct" or kind == "union" then
			local name = unescape(xml:match("<compoundname>(.-)</compoundname>")):gsub("%b<>", "")
			report(xml:match("^.*</sectiondef>(.*)") or xml, name:match("([%w_]+)%s*$"), true, id, kind)
		end
		for tag, block in xml:gmatch("<memberdef ([^>]*)>(.-)</memberdef>") do
			local name = unescape(block:match("<name>(.-)</name>") or "")
			report(block, name:gsub("^~", ""), false, xml_attribute(" " .. tag, "id"), xml_attribute(" " .. tag, "kind"))
		end
	end
end

--- Matches the attributes in the sources with doxygen's symbols.
---@return table<string, table> symbols by doxygen id: { name, labels, is_class, page, anchor, kind }
---@return string[] unmatched places with an attribute that doxygen has no symbol for
local function collect(xml, roots)
	local sources, symbols = {}, {}

	local function source(file)
		if sources[file] == nil then
			sources[file] = false
			local extension = path.extension(file)
			if extension == ".hpp" or extension == ".h" or extension == ".inl" or extension == ".cpp" then
				for _, root in ipairs(roots) do
					local full = path.is_absolute(file) and file or path.join(root, file)
					if os.isfile(full) then
						local text = io.readfile(full, { encoding = "binary" })
						sources[file] = text:find("[[", 1, true) and scan(text) or false
						if sources[file] and text:find("^// =+\r?\n// AUTO%-GENERATED") then
							for _, d in ipairs(sources[file]) do
								d.banner = GENERATED_LINES
							end
						end
						break
					end
				end
			end
		end
		return sources[file]
	end

	each_symbol(xml, function(file, line, name, is_class, id, kind)
		for _, d in ipairs(file and line and source(file) or {}) do
			local same_name = d.name == name or (d.name == "operator" and name:startswith("operator"))
			if same_name and d.is_class == is_class and line >= d.first and line <= d.last then
				d.matched = true
				local page, anchor = id:match("^(.*)_1(a%x+)$")
				symbols[id] = { name = name, labels = d.labels, is_class = is_class, page = (is_class and id or page) .. ".html",
					anchor = not is_class and anchor or nil, kind = kind }
			end
		end
	end)

	-- public headers exist twice, in src/ and include/, and doxygen only keeps one of them
	local function key(file, d)
		return string.format("%s:%d:%s", path.filename(file), d.last - (d.banner or 0), d.name or "")
	end
	local matched = {}
	for file, declarations in pairs(sources) do
		for _, d in ipairs(declarations or {}) do
			if d.matched then
				matched[key(file, d)] = true
			end
		end
	end

	local unmatched = {}
	for file, declarations in pairs(sources) do
		for _, d in ipairs(declarations or {}) do
			if not matched[key(file, d)] then
				table.insert(unmatched, string.format("%s:%d: [[%s]]", file, d.last, table.concat(d.labels, ", ")))
			end
		end
	end
	table.sort(unmatched)
	return symbols, unmatched
end

local function badges(labels)
	local out = {}
	for _, label in ipairs(labels) do
		table.insert(out, '<span class="mlabel toast-attribute">' .. escape(label) .. "</span>")
	end
	return table.concat(out)
end

--- Inserts text into html before the given offset.
local function insert(html, offset, text)
	return html:sub(1, offset - 1) .. text .. html:sub(offset)
end

--- Adds a class's badges after the page title, where doxygen puts `final` and `abstract`.
local function badge_title(html, symbol)
	local _, title = html:find('<div class="title">', 1, true)
	if not title then
		return nil
	end
	local stop = html:find("<", title + 1, true)
	local existing = '<span class="mlabels">'
	if html:sub(stop, stop + #existing - 1) == existing then
		return insert(html, html:find("</span></span>", stop, true) + #"</span>", badges(symbol.labels))
	end
	return insert(html, stop, existing .. badges(symbol.labels) .. "</span>")
end

--- Adds a member's badges to the right of its signature.
local function badge_member(html, symbol)
	local anchor = html:find('<a id="' .. symbol.anchor .. '"', 1, true)
	local _, start = html:find('<div class="memproto">', anchor or #html, true)
	local stop = start and html:find('</div><div class="memdoc">', start, true)
	if not stop then
		return nil
	end
	local signature = html:sub(start + 1, stop - 1)
	local right = signature:find('<td class="mlabels-right">', 1, true)
	if right then
		local at = signature:find("</span></span>", right, true) + #"</span>"
		signature = insert(signature, at, badges(symbol.labels))
	else
		-- doxygen leaves this table out when a member has no badges
		signature = '\n<table class="mlabels">\n  <tr>\n  <td class="mlabels-left">' .. signature
			.. '  </td>\n  <td class="mlabels-right">\n<span class="mlabels">' .. badges(symbol.labels)
			.. "</span>  </td>\n  </tr>\n</table>\n"
	end
	return html:sub(1, start) .. signature .. html:sub(stop)
end

--- Adds badges to the last column of a "List of all members" page.
local function badge_member_list(html, by_link, by_name)
	return (html:gsub('(<tr[^>]*><td class="entry">)([^\n]*)(</td></tr>)', function(open, row, close)
		local symbol = by_link[row:match('^<a class="el" href="([^"]*)"')]
		if not symbol then
			-- members without docs have no anchor, only a name and the page of their class
			local name, page = row:match('^<b>([%w_]+)</b> %(defined in <a class="el" href="([^"]*)"')
			symbol = name and by_name[page .. "#" .. name]
		end
		return symbol and open .. row .. badges(symbol.labels) .. close or nil
	end))
end

---@param args string[] unused
---@param opt table { editor, out }; out is the folder with doxygen's html/ and xml/, build/docs by default
---@return integer 0, attributes that match nothing are only reported
function main(args, opt)
	local out = opt.out or common.outdir()
	local html_dir, xml_dir = path.join(out, "html"), path.join(out, "xml")
	if not os.isdir(xml_dir) then
		raise("no doxygen XML in %s; run `xmake docs build` first", xml_dir)
	end

	local symbols, unmatched = collect(xml_dir, { common.root(), common.editor(opt.editor) })
	local by_page, by_link, by_name = {}, {}, {}
	for _, symbol in pairs(symbols) do
		by_page[symbol.page] = by_page[symbol.page] or {}
		table.insert(by_page[symbol.page], symbol)
		if symbol.anchor then
			by_link[symbol.page .. "#" .. symbol.anchor] = symbol
			if symbol.kind ~= "function" then -- overloads share a name
				by_name[symbol.page .. "#" .. symbol.name] = symbol
			end
		end
	end

	-- binary both ways: text mode would rewrite every line break on Windows
	local function edit(file, change)
		local html = io.readfile(file, { encoding = "binary" })
		if html:find("toast-attribute", 1, true) then
			return
		end
		local changed = change(html)
		if changed ~= html then
			io.writefile(file, changed, { encoding = "binary" })
		end
	end

	local classes, members = 0, 0
	for page, list in pairs(by_page) do
		local file = path.join(html_dir, page)
		if os.isfile(file) then
			edit(file, function(html)
				for _, symbol in ipairs(list) do
					local changed
					if symbol.is_class then
						changed = badge_title(html, symbol)
						classes = classes + (changed and 1 or 0)
					else
						changed = badge_member(html, symbol)
						members = members + (changed and 1 or 0)
					end
					html = changed or html
				end
				return html
			end)
		end
	end
	for _, file in ipairs(os.files(path.join(html_dir, "*-members.html"))) do
		edit(file, function(html)
			return badge_member_list(html, by_link, by_name)
		end)
	end

	for _, place in ipairs(unmatched) do
		cprint("${yellow}   no documented symbol for %s", place)
	end
	print(string.format("   attributes: badges on %d classes and %d members", classes, members))
	return 0
end

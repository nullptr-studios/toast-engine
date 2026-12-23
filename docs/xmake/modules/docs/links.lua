--[[
 * @file links.lua
 * @brief `xmake docs links`: check that every local link and image in the built site resolves.
 *
 * Doxygen warns about broken @ref targets, but it happily writes raw
 * Markdown links and <img> tags that point nowhere. This walks the HTML
 * output and checks every relative href/src, including #anchors that point
 * into our own pages. External links aren't fetched; that would make CI
 * flaky for no good reason.
]]

import("docs.common", { rootdir = path.join(os.scriptdir(), "..") })

--- Pulls attribute values out of tags with patterns. Doxygen's HTML is
--- regular enough that a real parser would buy us nothing.
---@param html string
---@return string[] links, table<string,boolean> ids
local function scan(html)
	local found, ids = {}, {}
	for tag in html:gmatch("<(%a[^>]*)>") do
		local name = tag:match("^(%a+)"):lower()
		for attr, value in tag:gmatch('([%w%-]+)%s*=%s*"([^"]*)"') do
			attr = attr:lower()
			if attr == "id" or attr == "name" then
				ids[value] = true
			elseif (attr == "href" and (name == "a" or name == "link"))
				or (attr == "src" and (name == "img" or name == "script" or name == "iframe"))
				or (attr == "data" and name == "object") then
				table.insert(found, value)
			end
		end
	end
	return found, ids
end

--- URL-decodes %XX escapes.
local function unquote(s)
	return (s:gsub("%%(%x%x)", function(h)
		return string.char(tonumber(h, 16))
	end))
end

---@param args string[] { html_dir }
---@return integer 0 when every link resolves
function main(args, opt)
	local dir = args[1] or path.join(common.outdir(), "html")
	local pages = os.files(path.join(dir, "**.html"))

	-- First pass: read every page once and remember its anchors, so the second
	-- pass can check "#fragment" links into other pages without re-reading them.
	local parsed = {}
	for _, page in ipairs(pages) do
		local list, ids = scan(io.readfile(page))
		parsed[path.normalize(page)] = { links = list, ids = ids }
	end

	-- Second pass: resolve each link relative to the page it's on.
	local broken = {}
	for page, info in pairs(parsed) do
		-- doxygen_crawl.html is doxygen's list of every anchor for search crawlers; it names anchors
		-- (enum values, mostly) that doxygen doesn't write, and no reader ever sees it
		local links = path.filename(page) == "doxygen_crawl.html" and {} or info.links
		for _, link in ipairs(links) do
			local external = link:match("^%a[%w+.-]*:") or link:startswith("//")
			if not external and not link:find("$relpath", 1, true) then
				local file, frag = link:match("^([^#?]*)[^#]*#?(.*)$")
				local target = page
				if file and #file > 0 then
					target = path.normalize(path.join(path.directory(page), unquote(file)))
				end
				-- doxygen links every .dox file to a source page it never generates
				if not os.exists(target) and not target:endswith("_8dox_source.html") then
					table.insert(broken, string.format("%s: %s (missing file)", path.relative(page, dir), link))
				elseif frag and #frag > 0 and parsed[target] then
					frag = unquote(frag)
					-- doxygen's member anchors ("a1b2...") and source line anchors
					-- ("l00042") are generated per build; trust those
					-- the letter bar of the globals and class index pages ("index_s") points at every
					-- letter, including ones with no entries
					if not parsed[target].ids[frag] and not frag:match("^[al]%x+$") and not frag:match("^l%d+$")
						and not frag:match("^index_.+$") then
						table.insert(broken, string.format("%s: %s (missing anchor)", path.relative(page, dir), link))
					end
				end
			end
		end
	end

	table.sort(broken)
	for _, b in ipairs(broken) do
		print(b)
	end
	print(string.format("   link check: %d pages, %d broken links", #pages, #broken))
	return #broken == 0 and 0 or 1
end

--[[
 * @file annotate.lua
 * @brief `xmake docs annotate`: draw red circles, boxes, arrows and numbered badges on screenshots.
 *
 *     xmake docs annotate              render every spec
 *     xmake docs annotate inspector    render one, by spec name
 *
 * Each spec is a Lua file in docs/images/annotations/ holding one table
 * (no `return`; xmake's io.load reads it, so comments are fine).
 * It names a raw capture in docs/images/raw/ and says what to draw on it. The
 * output is docs/images/out/<spec name>.svg: the PNG embedded as base64, with
 * the marks drawn as vector shapes on top. That way the marks stay crisp at
 * any zoom level, and nothing has to rasterize text or anti-alias curves.
 *
 *     {
 *         source = "workspace_main.png",
 *         crop = { 0, 0, 1600, 900 },   -- optional: x, y, w, h
 *         width = 900,                  -- optional: display width in px
 *         marks = {
 *             { "ellipse", 120, 80, 260, 40, label = "1" },  -- x, y, w, h
 *             { "box", 400, 300, 200, 120 },
 *             { "arrow", from = { 500, 400 }, to = { 380, 120 } },
 *             { "badge", at = { 700, 60 }, label = "2" },
 *             { "dim", 100, 60, 400, 300 },  -- darken everything outside
 *         },
 *     }
 *
 * Coordinates are pixels in the raw image, before cropping, so you can read
 * them straight off the capture. Keep it to four marks or fewer; an image that
 * needs more probably wants to be two images.
 *
 * You don't place the numbers. Each one goes to whichever spot around its mark
 * covers the least: never on another number, never cut off by the edge (the
 * picture grows a small margin when it has to). `at = "left"` on a mark asks for
 * a side: left, right, top, bottom, or a corner such as top_left.
 *
 * Strokes and numbers are sized for the page, not for the capture. A wide
 * capture is scaled down to fit the text column, so its marks are drawn
 * larger to come out the same size as on a small one. For a capture taken on a
 * scaled display, set `scale` (1.5 at 150%) so it's shown at its normal size.
]]

import("docs.common", { rootdir = path.join(os.scriptdir(), "..") })

local RED = "#e5322d"

-- sizes on the finished page, in CSS pixels. canvas units are these times `u`, see render()
local STROKE, RADIUS, FONT, PAD = 2.5, 10, 12, 3
-- the widest a picture gets in the page's text column
local COLUMN = 960

--- Reads width and height from a PNG's IHDR chunk (bytes 17..24, big-endian).
local function png_size(data)
	if data:sub(2, 4) ~= "PNG" then
		raise("not a PNG file")
	end
	return string.unpack(">I4I4", data, 17)
end

--- Base64 for the embedded PNG.
---
--- xmake ships core.base.base64, but it refuses inputs past a fixed buffer
--- size, and screenshots are well past it. This is the textbook version:
--- take 3 bytes, emit 4 characters of 6 bits each, pad the tail with '='.
--- Chunks are joined with table.concat, because building a multi-megabyte
--- string with .. would copy it once per chunk.
local B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"
local function b64(data)
	local out, n = {}, #data
	for i = 1, n, 3 do
		local a, b, c = data:byte(i, i + 2)
		local v = (a << 16) | ((b or 0) << 8) | (c or 0)
		local c1 = (v >> 18) & 63
		local c2 = (v >> 12) & 63
		local c3 = (v >> 6) & 63
		local c4 = v & 63
		out[#out + 1] = B64:sub(c1 + 1, c1 + 1) .. B64:sub(c2 + 1, c2 + 1)
			.. (b and B64:sub(c3 + 1, c3 + 1) or "=") .. (c and B64:sub(c4 + 1, c4 + 1) or "=")
	end
	return table.concat(out)
end

local function fmt(n)
	return string.format("%g", n)
end

--- SVG for one numbered badge: a red disc with a white rim and a white number.
local function badge(x, y, label, u)
	return string.format(
		'<g filter="url(#shadow)"><circle cx="%s" cy="%s" r="%s" fill="%s" stroke="#fff" stroke-width="%s"/>'
			.. '<text x="%s" y="%s" text-anchor="middle" dominant-baseline="central" font-family="Segoe UI, Helvetica, Arial, sans-serif" '
			.. 'font-weight="700" font-size="%s" fill="#fff">%s</text></g>',
		fmt(x), fmt(y), fmt(RADIUS * u), RED, fmt(1.5 * u), fmt(x), fmt(y + 0.5 * u), fmt(FONT * u), label)
end

--- SVG for an arrow from a to b.
---
--- The shaft stops short of the tip, so the line's square end doesn't poke out
--- past the sides of the arrowhead at steep angles.
local function arrow(a, b, u)
	local ang = math.atan(b[2] - a[2], b[1] - a[1])
	local head = 13 * u
	local sx, sy = b[1] - math.cos(ang) * head * 0.8, b[2] - math.sin(ang) * head * 0.8
	local lx, ly = b[1] - head * math.cos(ang - 0.45), b[2] - head * math.sin(ang - 0.45)
	local rx, ry = b[1] - head * math.cos(ang + 0.45), b[2] - head * math.sin(ang + 0.45)
	return string.format(
		'<g filter="url(#shadow)"><line x1="%s" y1="%s" x2="%s" y2="%s" stroke="%s" stroke-width="%s" stroke-linecap="round"/>'
			.. '<polygon points="%s,%s %s,%s %s,%s" fill="%s"/></g>',
		fmt(a[1]), fmt(a[2]), fmt(sx), fmt(sy), RED, fmt(STROKE * u),
		fmt(b[1]), fmt(b[2]), fmt(lx), fmt(ly), fmt(rx), fmt(ry), RED)
end

--- Area two rectangles { x, y, w, h } share.
local function overlap(a, b)
	local w = math.min(a[1] + a[3], b[1] + b[3]) - math.max(a[1], b[1])
	local h = math.min(a[2] + a[4], b[2] + b[4]) - math.max(a[2], b[2])
	return (w > 0 and h > 0) and w * h or 0
end

--- Pulls neighboring marks apart, so two rows of a list don't share a tangled border.
---
--- Marks that sit inside one another are left alone. A pair that overlaps by
--- more than a border's worth is a mistake in the spec, and gets reported.
---@param boxes number[][] { x1, y1, x2, y2 }, changed in place
---@param u number canvas units per page pixel
---@param name string spec name, for the warning
local function separate(boxes, u, name)
	local gap = (STROKE + 1.5) * u
	local slack = 2 * PAD * u
	local function inside(a, b)
		return a[1] >= b[1] - slack and a[2] >= b[2] - slack and a[3] <= b[3] + slack and a[4] <= b[4] + slack
	end
	for i = 1, #boxes do
		for k = i + 1, #boxes do
			local a, b = boxes[i], boxes[k]
			local shared = {}
			for axis = 1, 2 do
				shared[axis] = math.min(a[axis + 2], b[axis + 2]) - math.max(a[axis], b[axis]) + gap
			end
			if shared[1] > 0 and shared[2] > 0 and not inside(a, b) and not inside(b, a) then
				local axis = shared[1] < shared[2] and 1 or 2
				if shared[axis] > 16 * u then
					cprint("${yellow}   %s: marks %d and %d cross", name, i, k)
				else
					if a[axis] > b[axis] then
						a, b = b, a
					end
					local middle = (a[axis + 2] + b[axis]) / 2
					a[axis + 2], b[axis] = middle - gap / 2, middle + gap / 2
				end
			end
		end
	end
end

--- Picks a spot for every number.
---
--- Marks are handled in order. Each one tries eight spots around its box and
--- keeps the cheapest: touching a placed number costs the most, then covering
--- another mark, then hanging out of the crop, then covering its own contents.
---@param marks table[] the labelled boxes: { box = { x, y, w, h }, label, at }
---@param crop number[] x, y, w, h
---@param u number canvas units per page pixel
---@return table[] { x, y, label }
local function place(marks, crop, u)
	local r = RADIUS * u
	local placed = {}
	for _, m in ipairs(marks) do
		local x, y, w, h = m.box[1], m.box[2], m.box[3], m.box[4]
		local gap = r + STROKE * u / 2
		local spots = {
			top_left = { x, y, 0 },
			top_right = { x + w, y, 1 },
			bottom_left = { x, y + h, 2 },
			bottom_right = { x + w, y + h, 2 },
			left = { x - gap, y + h / 2, 1.5 },
			right = { x + w + gap, y + h / 2, 1.5 },
			top = { x + w / 2, y - gap, 3 },
			bottom = { x + w / 2, y + h + gap, 3 },
		}
		if h < 3.5 * r then
			-- on a single row of UI a corner number hides half the row; beside it hides nothing
			spots.left[3], spots.right[3] = 0, 0.5
			spots.top_left[3], spots.top_right[3] = 4, 4
		end
		local best, best_cost
		for _, name in ipairs({ "top_left", "left", "right", "top_right", "bottom_left", "bottom_right", "top", "bottom" }) do
			local s = spots[name]
			local disc = { s[1] - r, s[2] - r, 2 * r, 2 * r }
			local area = 4 * r * r
			local cost = s[3]
			if m.at == name then
				cost = cost - 40
			end
			for _, p in ipairs(placed) do
				local d = math.sqrt((p[1] - s[1]) ^ 2 + (p[2] - s[2]) ^ 2)
				if d < 2 * r + 3 * u then
					cost = cost + 1000
				end
			end
			for _, other in ipairs(marks) do
				local share = overlap(disc, other.box) / area
				if other == m then
					cost = cost + 4 * share
				elseif overlap(m.box, other.box) < m.box[3] * m.box[4] * 0.95 then
					-- inside a mark that contains this one, there's no way around covering it
					cost = cost + 30 * share
				end
			end
			cost = cost + 6 * (1 - overlap(disc, crop) / area)
			if not best_cost or cost < best_cost then
				best, best_cost = s, cost
			end
		end
		table.insert(placed, { best[1], best[2], m.label })
	end
	return placed
end

--- Renders one spec file to docs/images/out/<name>.svg.
---@param spec_file string
---@return string output path
local function render(spec_file)
	local root = common.root()
	local spec = io.load(spec_file)
	if type(spec) ~= "table" then
		raise("%s: a spec is a single Lua table, { source = ..., marks = { ... } }", path.filename(spec_file))
	end
	local src = path.join(root, "docs", "images", "raw", spec.source)
	if not os.isfile(src) then
		raise("%s: raw image %s doesn't exist", path.filename(spec_file), spec.source)
	end
	local data = io.readfile(src, { encoding = "binary" })
	local w, h = png_size(data)

	-- the crop becomes the viewBox, so the full image is still embedded but only
	-- the cropped window is shown; marks keep using raw-image coordinates
	local crop = spec.crop or { 0, 0, w, h }
	-- a crop that leaves the picture would show an empty border
	do
		local x2, y2 = math.min(crop[1] + crop[3], w), math.min(crop[2] + crop[4], h)
		local x1, y1 = math.max(crop[1], 0), math.max(crop[2], 0)
		crop = { x1, y1, x2 - x1, y2 - y1 }
	end
	local display_w = spec.width or crop[3] / (spec.scale or 1)
	-- canvas units per page pixel, after the page has shrunk a wide picture to its column
	local u = crop[3] / math.min(display_w, COLUMN)

	local shapes, labelled, badges = {}, {}, {}
	-- first the outline of every box and circle, so they can be moved apart before drawing
	local outlines, by_mark = {}, {}
	for i, m in ipairs(spec.marks or {}) do
		if m[1] == "ellipse" or m[1] == "box" then
			-- a mark on the very edge is pulled in, so its line isn't cut in half
			local pad, half = PAD * u, STROKE * u / 2
			local box = {
				math.max(m[2] - pad, crop[1] + half),
				math.max(m[3] - pad, crop[2] + half),
				math.min(m[2] + m[4] + pad, crop[1] + crop[3] - half),
				math.min(m[3] + m[5] + pad, crop[2] + crop[4] - half),
			}
			if box[3] <= box[1] or box[4] <= box[2] then
				raise("%s: mark %d is outside the crop", path.filename(spec_file), i)
			end
			table.insert(outlines, box)
			by_mark[i] = box
		end
	end
	separate(outlines, u, path.basename(spec_file))

	for i, m in ipairs(spec.marks or {}) do
		local kind = m[1]
		if kind == "dim" then
			-- an even-odd path: the whole image minus the hole we want to keep bright
			local x, y, mw, mh = m[2], m[3], m[4], m[5]
			table.insert(shapes, string.format(
				'<path fill="#000" fill-opacity="0.47" fill-rule="evenodd" d="M0 0H%dV%dH0Z M%s %sh%sv%sh-%sZ"/>',
				w, h, fmt(x), fmt(y), fmt(mw), fmt(mh), fmt(mw)))
		elseif kind == "ellipse" or kind == "box" then
			local x1, y1, x2, y2 = table.unpack(by_mark[i])
			local mw, mh = x2 - x1, y2 - y1
			if kind == "ellipse" then
				table.insert(shapes, string.format(
					'<ellipse cx="%s" cy="%s" rx="%s" ry="%s" fill="none" stroke="%s" stroke-width="%s" filter="url(#shadow)"/>',
					fmt(x1 + mw / 2), fmt(y1 + mh / 2), fmt(mw / 2), fmt(mh / 2), RED, fmt(STROKE * u)))
			else
				table.insert(shapes, string.format(
					'<rect x="%s" y="%s" width="%s" height="%s" rx="%s" fill="none" stroke="%s" stroke-width="%s" filter="url(#shadow)"/>',
					fmt(x1), fmt(y1), fmt(mw), fmt(mh), fmt(5 * u), RED, fmt(STROKE * u)))
			end
			if m.label then
				table.insert(labelled, { box = { x1, y1, mw, mh }, label = m.label, at = m.at })
			end
		elseif kind == "arrow" then
			table.insert(shapes, arrow(m.from, m.to, u))
		elseif kind == "badge" then
			table.insert(badges, { m.at[1], m.at[2], m.label })
		else
			raise("%s: mark %d has unknown kind '%s'", path.filename(spec_file), i, tostring(kind))
		end
	end
	for _, b in ipairs(place(labelled, crop, u)) do
		table.insert(badges, b)
	end

	-- grow the canvas where a number hangs over the edge of the picture
	local x1, y1, x2, y2 = crop[1], crop[2], crop[1] + crop[3], crop[2] + crop[4]
	local reach = (RADIUS + 3) * u
	for _, b in ipairs(badges) do
		x1, y1 = math.min(x1, b[1] - reach), math.min(y1, b[2] - reach)
		x2, y2 = math.max(x2, b[1] + reach), math.max(y2, b[2] + reach)
	end

	local parts = {
		string.format('<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
			.. 'width="%d" height="%d" viewBox="%s %s %s %s" role="img">',
			math.floor(display_w * (x2 - x1) / crop[3] + 0.5), math.floor(display_w * (y2 - y1) / crop[3] + 0.5),
			fmt(x1), fmt(y1), fmt(x2 - x1), fmt(y2 - y1)),
		string.format('<defs><filter id="shadow" x="-20%%" y="-20%%" width="140%%" height="140%%">'
			.. '<feDropShadow dx="0" dy="%s" stdDeviation="%s" flood-color="#000" flood-opacity="0.5"/></filter>', fmt(u), fmt(1.5 * u))
			-- the viewBox alone doesn't hide what's outside the crop: the margin added for the
			-- numbers would show the rest of the screenshot, so clip the picture to the crop
			.. string.format('<clipPath id="crop"><rect x="%s" y="%s" width="%s" height="%s"/></clipPath></defs>',
				fmt(crop[1]), fmt(crop[2]), fmt(crop[3]), fmt(crop[4])),
		string.format('<g clip-path="url(#crop)"><image width="%d" height="%d" xlink:href="data:image/png;base64,%s"/></g>', w, h, b64(data)),
	}
	table.join2(parts, shapes)
	for _, b in ipairs(badges) do
		table.insert(parts, badge(b[1], b[2], b[3], u))
	end
	table.insert(parts, "</svg>")

	local out = path.join(root, "docs", "images", "out", path.basename(spec_file) .. ".svg")
	os.mkdir(path.directory(out))
	io.writefile(out, table.concat(parts, "\n") .. "\n")
	return out
end

---@param args string[] spec names to render (default: all)
function main(args, opt)
	local dir = path.join(common.root(), "docs", "images", "annotations")
	local specs = os.files(path.join(dir, "*.lua"))
	table.sort(specs)
	local wanted, any = {}, false
	for _, a in ipairs(args or {}) do
		wanted[a] = true
		any = true
	end
	local count = 0
	for _, s in ipairs(specs) do
		if not any or wanted[path.basename(s)] then
			print("   " .. common.pretty(render(s)))
			count = count + 1
		end
	end
	print(string.format("   annotated %d images", count))
end

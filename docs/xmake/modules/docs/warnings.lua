--[[
 * @file warnings.lua
 * @brief Sorts doxygen's warnings.log into the ones that fail a strict build and the ones that don't.
]]

import("docs.common", { rootdir = path.join(os.scriptdir(), "..") })

--- Joins every C++ file of some folders into one string, to look names up in
---@param dirs string[]
---@return string
local function _read_sources(dirs)
	local parts = {}
	for _, dir in ipairs(dirs) do
		for _, file in ipairs(os.files(path.join(dir, "**.?pp"))) do
			table.insert(parts, io.readfile(file))
		end
	end
	return table.concat(parts, "\n")
end

--- Lowercase path with forward slashes, for prefix checks
local function _normal(text)
	return (text:gsub("\\", "/"):lower())
end

--- Undoes the escaping of XML text
local function _unescape(text)
	return (text:gsub("&lt;", "<"):gsub("&gt;", ">"):gsub("&quot;", '"'):gsub("&apos;", "'"):gsub("&amp;", "&"))
end

--- Looks up which symbols are declared in a header, which only exist in a .cpp file and which are the editor's
---
--- A warning doesn't tell: it may name the .cpp file for a function its header declares, or no file at all.
--- The XML output has the declaration of every symbol.
---@param dir string folder with doxygen's XML
---@param editor string the toast-editor checkout
---@return table<string, boolean> in_header true for symbols a header declares, false for the ones that are only in a .cpp file
---@return table<string, boolean> in_editor true for symbols that only toast-editor has
local function _read_declarations(dir, editor)
	local in_header, in_editor = {}, {}
	local function add(name, location)
		local header, outside = false, false
		for file in location:gmatch('file="([^"]+)"') do
			header = header or not file:endswith(".cpp")
			-- the XML has the editor's paths relative to its checkout
			outside = outside or not os.isfile(path.join(editor, file))
		end
		name = _unescape(name)
		-- an overload in a header is enough
		in_header[name] = in_header[name] or header
		in_editor[name] = in_editor[name] ~= false and not outside
	end

	for _, file in ipairs(os.files(path.join(dir, "*.xml"))) do
		local text = io.readfile(file)
		for member in text:gmatch("<memberdef .-</memberdef>") do
			-- symbols of the global namespace only have a name
			local name = member:match("<qualifiedname>(.-)</qualifiedname>") or member:match("<name>(.-)</name>")
			local location = member:match("<location [^>]*>")
			if name and location then
				add(name, location)
			end
		end
		-- the last location is the one of the class itself. The ^ matters: without it a file with no location takes minutes
		local compound = text:match("<compoundname>(.-)</compoundname>")
		local location = text:match("^.*(<location [^>]*>)")
		if compound and location then
			add(compound, location)
		end
	end
	return in_header, in_editor
end

--- Full name of the symbol a "not documented" warning is about, nil if it can't be told
---@param line string
---@return string?
local function _symbol(line)
	local name = line:match("warning: parameters of member (.+) are not documented")
		or line:match("warning: return type of member (.+) is not documented")
		or line:match("warning: Compound (.+) is not documented")
	if name then
		return name
	end
	local member, kind, scope = line:match("warning: Member (.+) %(%a[%a ]*%) of (%a+) (.+) is not documented")
	if not member then
		return nil
	end
	-- "copyText(char(&to)[N], std::string_view from)", "g_active", "operator()(int a)"
	member = member:match("^(operator%s*%(%))") or member:match("^[^%(]+") or member
	return kind == "file" and member or (scope .. "::" .. member)
end

--- Sorts the warnings of a doxygen run
---
--- Four kinds never fail a build:
--- - the cppreference tag file lists symbols doxygen can't match (std::experimental and friends);
---   those are about the third-party file, not our docs
--- - "graph not generated, too many nodes" is the Doxyfile's DOT_GRAPH_MAX_NODES cap doing its job:
---   a graph of 100 boxes helps nobody
--- - the engine's own tools, toast-editor and the extensions (which live in their own repos) don't have to
---   document every item, so "not documented" is let through there; any other warning, like a broken reference, still fails
--- - the same goes for what only exists in a .cpp file. What a header declares has to be documented, even
---   when the warning points at its definition
---@param log string path of warnings.log
---@param xml string folder with doxygen's XML
---@param editor string the toast-editor checkout
---@return table { failing = string[], noise = integer, capped = integer, relaxed = integer }
function classify(log, xml, editor)
	local result = { failing = {}, noise = 0, capped = 0, relaxed = 0 }
	if not os.isfile(log) then
		return result
	end

	local tools_dir = path.join(common.root(), "tools")
	local extension_dirs = {}
	for _, dir in ipairs((common.extensions())) do
		table.insert(extension_dirs, path.join(dir, "src"))
	end
	local prefixes = {}
	for _, dir in ipairs(table.join({ tools_dir, editor }, extension_dirs)) do
		table.insert(prefixes, _normal(dir) .. "/")
	end

	local in_header, in_editor
	local function is_source_or_editor(line)
		if not in_header then
			in_header, in_editor = _read_declarations(xml, editor)
		end
		local symbol = _symbol(line)
		if symbol and in_header[symbol] ~= nil then
			return not in_header[symbol] or in_editor[symbol]
		end
		return line:match("%.cpp:%d+: warning:") ~= nil
	end

	local tools_text, extensions_text
	local function is_relaxed(line)
		if not (line:find("not documented", 1, true) or line:find("Documentation for enum member", 1, true)) then
			return false
		end
		if is_source_or_editor(line) then
			return true
		end
		local lower = _normal(line)
		for _, prefix in ipairs(prefixes) do
			if lower:startswith(prefix) then
				return true
			end
		end

		-- "<finish>:1: warning: parameters of member console::Progress::finish are not documented" has no file,
		-- and an override without docs is reported at the base class, so look the name up in the sources
		local member = line:match("warning: parameters of member (.+) are not documented")
		if not member then
			return false
		end
		local names = member:split("::", { plain = true })
		local call, owner = names[#names] .. "(", names[#names - 1]

		-- extensions put everything in a namespace of their own; a specialization of an engine template
		-- (toast::lua::Convert< steam::timeline::Event >) belongs to the namespace of its argument
		local namespace = member:match("<%s*([%w_]+)::") or names[1]
		extensions_text = extensions_text or _read_sources(extension_dirs)
		if #names > 1 and namespace ~= "toast" and extensions_text:find("namespace " .. namespace, 1, true)
			and extensions_text:find(call, 1, true) then
			return true
		end
		if not line:startswith("<") then
			return false
		end
		tools_text = tools_text or _read_sources({ tools_dir })
		return tools_text:find(call, 1, true) ~= nil and (owner == nil or tools_text:find(owner, 1, true) ~= nil)
	end

	for line in io.lines(log) do
		if line:find("warning:", 1, true) then
			if line:find("tag.xml", 1, true) then
				result.noise = result.noise + 1
			elseif line:find("not generated, too many nodes", 1, true) then
				result.capped = result.capped + 1
			elseif is_relaxed(line) then
				result.relaxed = result.relaxed + 1
			else
				table.insert(result.failing, line)
			end
		end
	end
	return result
end

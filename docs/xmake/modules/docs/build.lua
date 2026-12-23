--[[
 * @file build.lua
 * @brief `xmake docs build`: lint, generate the Lua pages, run doxygen, add attribute badges, check links.
]]

import("docs.common", { rootdir = path.join(os.scriptdir(), "..") })
import("docs.lint", { rootdir = path.join(os.scriptdir(), "..") })
import("docs.luaapi", { rootdir = path.join(os.scriptdir(), "..") })
import("docs.attributes", { rootdir = path.join(os.scriptdir(), "..") })
import("docs.links", { rootdir = path.join(os.scriptdir(), "..") })

--- Builds the whole site into build/docs/html.
---
--- The order matters. The lint runs first because it takes a second and
--- doxygen takes minutes, and there's no point waiting for doxygen to tell
--- you about a page the lint would have rejected anyway. The generated Lua
--- pages have to exist before doxygen reads its INPUT. The link check runs
--- last because it reads the HTML doxygen wrote.
---@param args string[] unused
---@param opt table { strict, open, editor, skip_lint }
function main(args, opt)
	local root = common.root()
	local out = common.outdir()
	-- not under build/: the Doxyfile excludes */build/* so build trees of the inputs stay out
	local generated = path.join(common.root(), "docs", ".generated")
	local editor = common.editor(opt.editor)
	local doxygen = common.doxygen()
	local dot = common.dot()

	os.mkdir(out)
	os.tryrm(generated)
	os.tryrm(path.join(out, "xml")) -- pages of removed symbols would stay behind
	os.mkdir(generated)

	if not opt.skip_lint then
		cprint("${bright}-- prose lint")
		if lint.main({}, {}) ~= 0 then
			raise("prose lint failed; fix the findings above (or mark a deliberate one with lint-ok)")
		end
	end

	cprint("${bright}-- lua and xmake reference pages")
	luaapi.main({ generated }, {})

	cprint("${bright}-- doxygen (editor at %s)", editor)
	local _, missing = common.extensions()
	for _, name in ipairs(missing) do
		cprint("${yellow}   %s isn't checked out, its API reference is left out", name)
	end
	local envs = {
		TOAST_EDITOR_DIR = editor,
		TOAST_EXTENSION_INPUTS = common.extension_inputs(),
		TOAST_VERSION = common.version(),
		TOAST_DOCS_GENERATED = generated,
		-- strict mode is enforced below, after the tag file noise is filtered out
		TOAST_DOCS_WARN_AS_ERROR = "NO",
		TOAST_DOT_PATH = path.directory(dot),
	}
	os.execv(doxygen, { "docs/Doxyfile" }, { curdir = root, envs = envs })

	-- doxygen writes warnings to a log instead of the console (QUIET=YES), so
	-- count them here; nobody reads a log they don't know about
	local log = path.join(out, "warnings.log")
	-- the cppreference tag file lists symbols doxygen can't match (std::experimental and friends);
	-- those warnings are about the third-party file, not our docs, so they don't count
	-- "graph not generated, too many nodes" is the Doxyfile's DOT_GRAPH_MAX_NODES cap doing its job: a graph of
	-- 100 boxes helps nobody, so those are counted on their own and don't fail a strict build either
	-- the engine's own tools don't have to document every item, so "not documented" under tools/ is counted apart;
	-- any other warning there, like a broken reference, still fails
	local count, noise, capped, tools = 0, 0, 0, 0
	local tools_dir = path.join(root, "tools"):gsub("\\", "/"):lower() .. "/"
	local tools_text
	local function in_tools(line)
		if not (line:find("not documented", 1, true) or line:find("Documentation for enum member", 1, true)) then
			return false
		end
		if line:gsub("\\", "/"):lower():startswith(tools_dir) then
			return true
		end
		-- "<finish>:1: warning: parameters of member console::Progress::finish are not documented" has no file,
		-- so look for the class and the function in the tools' sources
		local member = line:match("^<.->:%d+: warning: parameters of member (%S+) are not documented")
		if not member then
			return false
		end
		if not tools_text then
			local parts = {}
			for _, file in ipairs(os.files(path.join(root, "tools", "**.?pp"))) do
				table.insert(parts, io.readfile(file))
			end
			tools_text = table.concat(parts, "\n")
		end
		local names = member:split("::", { plain = true })
		local owner = names[#names - 1]
		return tools_text:find(names[#names] .. "(", 1, true) ~= nil
			and (owner == nil or tools_text:find(owner, 1, true) ~= nil)
	end
	if os.isfile(log) then
		for line in io.lines(log) do
			if line:find("warning:", 1, true) then
				if line:find("tag.xml", 1, true) then
					noise = noise + 1
				elseif line:find("not generated, too many nodes", 1, true) then
					capped = capped + 1
				elseif in_tools(line) then
					tools = tools + 1
				else
					count = count + 1
				end
			end
		end
	end
	local index = path.join(out, "html", "index.html")
	cprint("${bright}-- done:${clear} %s (%d warnings, %d from the cppreference tag file, %d graphs over the size cap, %d undocumented in tools/; see %s)",
		index, count, noise, capped, tools, log)
	if opt.strict and count > 0 then
		raise("%d doxygen warnings with --strict; see %s", count, log)
	end

	cprint("${bright}-- attribute badges")
	attributes.main({}, { editor = editor })

	cprint("${bright}-- link check")
	if links.main({ path.join(out, "html") }, {}) ~= 0 then
		raise("broken links in the built site")
	end

	if opt.open then
		os.openfile(index)
	end
end

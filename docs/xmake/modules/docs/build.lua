--[[
 * @file build.lua
 * @brief `xmake docs build`: lint, generate the Lua pages, run doxygen, add attribute badges, check links.
]]

import("docs.common", { rootdir = path.join(os.scriptdir(), "..") })
import("docs.lint", { rootdir = path.join(os.scriptdir(), "..") })
import("docs.luaapi", { rootdir = path.join(os.scriptdir(), "..") })
import("docs.attributes", { rootdir = path.join(os.scriptdir(), "..") })
import("docs.warnings", { rootdir = path.join(os.scriptdir(), "..") })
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
	local found = warnings.classify(log, path.join(out, "xml"), editor)
	local count = #found.failing
	local index = path.join(out, "html", "index.html")
	cprint("${bright}-- done:${clear} %s (%d warnings, %d from the cppreference tag file, %d graphs over the size cap, %d undocumented in .cpp files, tools/, the editor and the extensions; see %s)",
		index, count, found.noise, found.capped, found.relaxed, log)
	-- a CI log is all there is to look at when this fails there
	for _, line in ipairs(found.failing) do
		print("%s", line)
	end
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

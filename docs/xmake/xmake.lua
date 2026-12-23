--[[
 * @file xmake.lua
 * @brief The `xmake docs` task: builds, checks and publishes the documentation site.
 *
 * Everything the docs need runs through xmake, so there's nothing to install
 * beyond what building the engine already needs, plus doxygen and graphviz.
 *
 *     xmake docs                    build the site (same as `xmake docs build`)
 *     xmake docs --strict build     warnings are errors; what CI runs
 *     xmake docs --open build       build, then open it in a browser
 *     xmake docs lint [files...]    prose lint on pages, READMEs and comments
 *     xmake docs check <paths...>   doxygen warnings for just these paths, fast
 *     xmake docs links              check every local link in the built site
 *     xmake docs attributes         add custom attribute badges to the built site
 *     xmake docs luaapi             regenerate the Lua and xmake reference pages
 *     xmake docs annotate [names]   render screenshot annotations to SVG
 *     xmake docs examples           build every tutorial project against TOAST_SDK
 *     xmake docs --ref=origin/dev comment-only
 *                                   prove a change only touched comments
 *
 * Options go before the action name: xmake stops reading options at the
 * first plain argument.
 *
 * The real work lives in modules/docs/*.lua, one module per action.
]]

task("docs")
	set_category("plugin")

	on_run(function()
		import("core.base.option")
		local action = option.get("action") or "build"
		local modules = path.join(os.scriptdir(), "modules")
		local name = action:gsub("%-", "_")
		local mod = import("docs." .. name, { rootdir = modules, try = true, anonymous = true })
		if not mod then
			raise("xmake docs: unknown action '%s' (build, lint, check, links, attributes, luaapi, annotate, examples, comment-only)", action)
		end
		local rc = mod.main(option.get("args") or {}, {
			strict = option.get("strict"),
			open = option.get("open"),
			editor = option.get("editor"),
			ref = option.get("ref"),
			baseline = option.get("baseline"),
			stats = option.get("stats"),
			skip_lint = option.get("skip-lint"),
			os = option.get("os"),
		})
		-- check actions return a count of problems; anything but 0 fails the command
		if type(rc) == "number" and rc ~= 0 then
			os.exit(rc)
		end
	end)

	set_menu({
		usage = "xmake docs [options] [action] [args...]",
		description = "Build and check the Toast Engine documentation site.",
		options = {
			{ nil, "action", "v", "build", "What to do: build, lint, check, links, attributes, luaapi, annotate, examples, comment-only." },
			{ nil, "strict", "k", nil, "Treat doxygen warnings as errors." },
			{ nil, "open", "k", nil, "Open the site after building it." },
			{ nil, "skip-lint", "k", nil, "Skip the prose lint during build." },
			{ nil, "stats", "k", nil, "Print per-page prose metrics (lint)." },
			{ "e", "editor", "kv", nil, "Path to the toast-editor checkout (default: TOAST_EDITOR_DIR or ../toast-editor)." },
			{ nil, "ref", "kv", nil, "Git ref to compare against (comment-only)." },
			{ nil, "baseline", "kv", nil, "Snapshot folder to compare against (comment-only)." },
			{ nil, "os", "kv", nil, "Platform name for examples: windows or linux." },
			{ nil, "args", "vs", nil, "Files, folders or names, depending on the action." },
		},
	})
task_end()

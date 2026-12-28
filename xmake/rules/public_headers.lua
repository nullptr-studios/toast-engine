--[[
 * @file public_headers.lua
 * @author Xein
 * @date 27 Nov 2026
 * @brief The toast.public_headers rule: mirrors exported headers from src/ into include/
]]

--- Publishes a module's public headers by copying them from src/ into include/
---
--- A header counts as public when it uses the module's export macro
--- (`TOAST_API`, or `<NS>_API` for extensions). A header with nothing to export
--- (header-only structs, inline helpers, interfaces) opts in with an `@api`
--- line in its file comment, naming the macro: `@api TOAST_API` or
--- `@api <NS>_API`. `toast.public_headers` still works for the same purpose, but
--- the marker keeps the decision in the header itself. Anything that includes
--- the module gets include/ on its include path. The module itself keeps
--- compiling against src/. Every build rewrites include/ from scratch in effect:
--- files that stopped being public are deleted.
---
--- The rule refuses to build if a public header includes a private one, because
--- users of the module would get a "file not found" they can't fix. The error
--- names both headers.
---@value toast.api_macro string Macro that marks a header as public, set by toast.extension, default "TOAST_API"
---@value toast.public_headers string[] Headers (relative to src/) to publish even without the macro, prefer an `@api` line in the header
---@value toast.public_src string Folder scanned for headers, default "src"
---@value toast.public_out string Folder the mirror is written to, default "include"
---@usage
--- target("toast-engine")
---     add_rules("toast.public_headers")
---     add_toast_public_headers("toast/math.hpp")
rule("toast.public_headers")
	on_load(function(target)
		local out = path.join(target:scriptdir(), target:values("toast.public_out") or "include")
		-- interface only: the module itself compiles against src/, a second copy of the same header would break #pragma once
		target:add("includedirs", out, { interface = true })
	end)

	before_build(function(target)
		import("core.base.option")

		local macro = target:values("toast.api_macro") or "TOAST_API"
		local srcdir = path.join(target:scriptdir(), target:values("toast.public_src") or "src")
		local outdir = path.join(target:scriptdir(), target:values("toast.public_out") or "include")

		-- The build runs in four passes:
		--   1. collect: every .hpp that mentions the macro (an `@api <macro>` line
		--      counts, and so does `@api TOAST_API` in an extension), plus the explicit list.
		--      `public` maps "toast/foo.hpp" -> file content.
		--   2. validate: scan each public header's #includes. An .inl is pulled
		--      along automatically (it's part of its header). A project-local
		--      header that isn't public is an error.
		--   3. mirror: write each file into include/, but only when the content
		--      changed, so timestamps stay put and nothing rebuilds for no reason.
		--   4. prune: delete anything in include/ we didn't write this time, so a
		--      header that loses its macro disappears from the public API.
		local public = {}
		for _, fp in ipairs(os.files(path.join(srcdir, "**.hpp"))) do
			local content = io.readfile(fp)
			if content and (content:find(macro, 1, true) or content:find("@api%s+TOAST_API")) then
				public[path.relative(fp, srcdir):gsub("\\", "/")] = content
			end
		end
		for _, rel in ipairs(table.wrap(target:values("toast.public_headers"))) do
			local fp = path.join(srcdir, rel)
			if not os.isfile(fp) then
				raise("toast.public_headers lists %s but %s does not exist", rel, fp)
			end
			public[rel:gsub("\\", "/")] = io.readfile(fp)
		end

		local errors = {}
		local inls = {}
		for rel, content in pairs(public) do
			for raw in content:gmatch("#include%s*[<\"]([^>\"]+)[>\"]") do
				local inc = raw:gsub("\\", "/")
				-- An .inl include is either relative to the header's folder
				-- ("event.inl") or rooted at src/ ("toast/events/event.inl").
				-- Prefer the rooted form when that file exists.
				if inc:endswith(".inl") then
					local inl = path.join(path.directory(rel), path.filename(inc)):gsub("\\", "/")
					if os.isfile(path.join(srcdir, inc)) then
						inl = inc
					end
					inls[inl] = true
				elseif os.isfile(path.join(srcdir, inc)) and not public[inc] then
					table.insert(errors, string.format("%s includes private header %s", rel, inc))
				end
			end
		end
		if #errors > 0 then
			raise("public header leaks private headers (add %s to them or move the include to the .cpp):\n  %s",
				macro, table.concat(errors, "\n  "))
		end

		-- the same comment as in the reflection generator's files
		local banner = [[
// ============================================================
// AUTO-GENERATED FILE - DO NOT MODIFY DIRECTLY
// Changes will not persist
// ============================================================

]]

		local wanted = {}
		local function mirror(rel, content)
			content = banner .. content
			local dst = path.join(outdir, rel)
			wanted[path.normalize(dst)] = true
			if not os.isfile(dst) or io.readfile(dst) ~= content then
				os.mkdir(path.directory(dst))
				io.writefile(dst, content)
				if option.get("verbose") then
					cprint("${dim}public header %s", rel)
				end
			end
		end
		for rel, content in pairs(public) do
			mirror(rel, content)
		end
		for rel, _ in pairs(inls) do
			local src = path.join(srcdir, rel)
			if os.isfile(src) then
				mirror(rel, io.readfile(src))
			end
		end

		for _, fp in ipairs(os.files(path.join(outdir, "**"))) do
			if not wanted[path.normalize(fp)] then
				os.rm(fp)
			end
		end
	end)

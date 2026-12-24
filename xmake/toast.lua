--[[
 * @file toast.lua
 * @author Xein
 * @date 14 Dec 2026
 * @brief Description-scope helpers an extension's xmake.lua calls (get_toast_sdk, add_toast_extensions...)
]]

-- this file sits in the xmake folder of the sdk
local sdkdir = path.directory(os.scriptdir())

--- Returns the engine SDK folder: TOAST_SDK, then `--toast_sdk`, then the SDK
--- this file was loaded from
---@return string
function get_toast_sdk()
	local sdk = os.getenv("TOAST_SDK")
	if sdk and #sdk > 0 then
		return sdk
	end
	sdk = get_config("toast_sdk")
	if sdk and #sdk > 0 then
		return sdk
	end
	return sdkdir
end

--- Returns the editor SDK's include folder (the one holding `editor/viewport.hpp`,
--- `editor/workspace_host.hpp`...), or nil when there's no editor to build against
---
--- The editor exports TOAST_EDITOR_SDK (its own `sdk/editor` folder) when it starts,
--- so builds it runs, and terminals opened after it ran once, find it with no setup.
--- `--toast_editor_sdk` overrides it, for CI or a second editor build. Use the result
--- to compile your editor parts in or out, so the same extension builds for a shipped game:
---@usage
--- local editor_include = toast_editor_include()
--- target("myrenderer", function()
---     add_rules("toast.extension")
---     if editor_include then
---         add_includedirs(editor_include)
---         add_defines("MYR_HAS_EDITOR=1")
---     end
--- end)
---@return string|nil
function toast_editor_include()
	for _, sdk in ipairs({ get_config("toast_editor_sdk"), os.getenv("TOAST_EDITOR_SDK") }) do
		if sdk and #sdk > 0 then
			local include = path.join(sdk, "include")
			if os.isfile(path.join(include, "editor", "viewport.hpp")) then
				return path.absolute(include)
			end
		end
	end
	return nil
end

--- Describes one extension dependency for add_toast_extensions()
---
--- `key` can be an extension id ("com.toast.input"), a git URL, or a folder. A string
--- that contains "://" or ends in .git is a URL, an existing folder is a path,
--- and anything else is an id. An id is looked up among the checkouts next to
--- your project and in your manifest's dependencies. Pass `opt.path` or
--- `opt.url` when the guess would be wrong.
---@param key string|table An id, URL or folder, or a table with id, url or path
---@param opt table|nil `{path=, url=}` to force where the extension comes from
---@return table The request, ready for add_toast_extensions()
---@usage
--- add_toast_extensions(get_toast_extension("com.toast.input", {path = "../toast-input"}))
-- takes an id a git url or a folder and opt can force a path or url
function get_toast_extension(key, opt)
	if type(key) == "table" then
		opt = key
		key = opt.id or opt.url or opt.path
	end
	opt = opt or {}
	if not key or #key == 0 then
		os.raise("get_toast_extension needs an id, a git url or a folder")
	end

	local extension = { key = key, path = opt.path, url = opt.url }
	if key:find("://", 1, true) or key:endswith(".git") then
		extension.url = extension.url or key
	elseif not opt.path and os.isdir(path.absolute(key, os.projectdir())) then
		extension.path = key
	else
		extension.id = key
	end
	if extension.path then
		extension.path = path.absolute(extension.path, os.projectdir())
	end
	return extension
end

--- Adds extension dependencies to the current target and enables the
--- toast.extensions rule, which builds and links them
---
--- Takes strings (anything get_toast_extension accepts), request tables, or
--- lists of either. Dependencies in the .toast manifest are picked up anyway.
--- This is for targets without a manifest (tools, tests, the game's lib) or for
--- extra ones.
---@param ... string|table The dependencies
---@usage
--- target("game")
---     add_toast_extensions("com.toast.input", "https://github.com/me/toast-curves.git")
function add_toast_extensions(...)
	for _, item in ipairs({ ... }) do
		local list = (type(item) == "table" and not item.key) and item or { item }
		for _, extension in ipairs(list) do
			if type(extension) == "string" then
				extension = get_toast_extension(extension)
			end
			add_values("toast.extensions", extension.key .. "|" .. (extension.path or "") .. "|" .. (extension.url or ""))
		end
	end
	add_rules("toast.extensions")
end

--- Publishes headers that don't use the export macro (paths relative to src/),
--- see the toast.public_headers rule
---@param ... string Header paths
function add_toast_public_headers(...)
	add_values("toast.public_headers", ...)
end

--- Lists extra runtime files (third-party DLLs, data) that install copies into bin/
---@param ... string File paths or globs, relative to the xmake.lua
function add_toast_bin_files(...)
	add_values("toast.bin_files", ...)
end

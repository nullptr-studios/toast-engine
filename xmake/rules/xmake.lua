--[[
 * @file xmake.lua
 * @author Xein
 * @date 27 Nov 2026
 * @brief Registers the Toast Engine build options, the shared module folder and every rule
 *
 * Three command-line options control where things come from. You rarely set
 * them by hand: the editor sets TOAST_SDK for you, and the extensions rule
 * passes toast_deps and toast_bin when it builds a dependency.
]]

--- Where the engine SDK lives, for extensions built outside the engine repo
---
--- The TOAST_SDK environment variable wins over this when both are set,
--- because the editor exports TOAST_SDK and a stale cached --toast_sdk from an
--- older install shouldn't override it.
---@usage
--- xmake f --toast_sdk=C:/toast/sdk
option("toast_sdk", function()
	set_default("")
	set_showmenu(true)
	set_description("Folder of the Toast Engine SDK (what `xmake install` of the engine produces)")
end)

--- Install folders of already-built dependencies, separated by `;`
---
--- When the extensions rule builds a dependency, it passes the dependency's
--- own dependency closure here so that build doesn't resolve and rebuild them
--- all over again. Leave it empty in your own builds; empty means "build
--- what you need from source".
option("toast_deps", function()
	set_default("")
	set_showmenu(true)
	set_description("Install folders of the extensions this one depends on, ';' separated (set by the engine, empty builds them from their checkouts)")
end)

--- The game project's bin folder; install copies extra runtime files listed with add_toast_bin_files() here so the game
--- can find them
option("toast_bin", function()
	set_default("")
	set_showmenu(true)
	set_description("bin folder of the project, extra binaries of an extension are copied there")
end)

--- The editor SDK folder (`sdk/editor` next to the editor binary), only needed when building outside the editor against
--- a specific editor build; normally toast_editor_include() reads the TOAST_EDITOR_SDK the editor exports
---@usage
--- xmake f --toast_editor_sdk=C:/toast-editor/build/windows/x64/releasedbg/sdk/editor
option("toast_editor_sdk", function()
	set_default("")
	set_showmenu(true)
	set_description("Folder of the Toast Editor SDK (sdk/editor next to the editor), overrides TOAST_EDITOR_SDK")
end)

add_moduledirs(path.join(os.scriptdir(), "modules"))

-- the engine uses the release crt in every mode and packages have to match it
if is_plat("windows") then
	set_runtimes("MD")
	add_requireconfs("**", { configs = { runtimes = "MD" } })
end

includes("sdk.lua")
includes("extensions.lua")
includes("public_headers.lua")
includes("reflect.lua")
includes("extension.lua")
includes("tests.lua")
includes("format.lua")
includes("symbols.lua")

--[[
 * @file nvim-dap.lua
 * @author Xein
 * @date 24 Dec 2026
 * @brief toast-dap for nvim-dap

 Start nvim in the folder of the game's .toast file, open the project in the editor or run it with the player, then :DapContinue
]]

local dap = require("dap")

local sdk = assert(os.getenv("TOAST_SDK"), "TOAST_SDK isn't set, pick an SDK in the editor's start window")
local windows = vim.fn.has("win32") == 1

dap.adapters.toast = {
	type = "executable",
	command = vim.fs.joinpath(vim.fs.normalize(sdk), windows and "toast-dap.exe" or "toast-dap"),
}

local configurations = {
	{ type = "toast", request = "attach", name = "Toast: attach", project = "${workspaceFolder}" },
}

for _, language in ipairs({ "lua", "c", "cpp" }) do
	dap.configurations[language] = vim.list_extend(dap.configurations[language] or {}, configurations)
end

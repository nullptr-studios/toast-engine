--[[
 * @file xmake.lua
 * @author Xein
 * @date 14 Dec 2026
 * @brief Entry point an extension's xmake.lua includes to get every Toast Engine rule and helper
 *
 * This folder is copied into the SDK as `<sdk>/xmake`, so an extension outside
 * the engine repo pulls everything in with one line:
 *
 *     includes(path.join(os.getenv("TOAST_SDK"), "xmake"))
 *
 * After that, `add_rules("toast.extension")` and the add_toast_* helpers from
 * toast.lua are available.
]]

includes("rules/xmake.lua")
includes("toast.lua")

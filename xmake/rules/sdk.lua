--[[
 * @file sdk.lua
 * @author Xein
 * @date 14 Dec 2026
 * @brief The toast.sdk rule: compile and link against an installed engine SDK
]]

--- Points a target at the engine SDK: headers, the import library, Tracy and the C++23 settings
---
--- Inside the engine repo this rule does nothing, because
--- `add_deps("toast-engine")` already provides all of that. Outside it, the
--- SDK folder comes from TOAST_SDK or `--toast_sdk`. After a build, binary
--- targets (tests, small tools) get the engine DLLs copied next to them so
--- they run without PATH tricks.
---
--- You normally get this rule through toast.extension or toast.tests rather
--- than adding it yourself.
---@usage
--- target("my_tool")
---     set_kind("binary")
---     add_rules("toast.sdk")
---     add_files("src/main.cpp")
rule("toast.sdk")
	on_load(function(target)
		import("toast.sdk")
		sdk.apply(target)
	end)

	after_build(function(target)
		import("toast.sdk")
		if target:is_binary() then
			sdk.copy_binaries(target)
		end
	end)

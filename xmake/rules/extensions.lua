--[[
 * @file extensions.lua
 * @author Xein
 * @date 14 Dec 2026
 * @brief The toast.extensions rule: find, build and link the extensions a target depends on
]]

--- Resolves a target's extension dependencies, builds them if needed, and links them in
---
--- Dependencies come from two places: the `dependencies` list in the target's
--- .toast manifest, and anything passed to add_toast_extensions(). Each one
--- is found (a sibling checkout, a path, or a git clone), built into
--- build/deps/<id> with its own isolated xmake config, and then added to the
--- target's include dirs, link dirs and links. See modules/toast/extensions.lua
--- for the lookup order and the rebuild rules.
---
--- Binary targets get the dependencies' DLLs copied next to them after the
--- build.
---@usage
--- target("my_game")
---     add_rules("toast.extension")
---     add_toast_extensions("com.mafia.physics", "https://github.com/me/my-extension.git")
rule("toast.extensions")
	on_load(function(target)
		import("toast.extensions")
		extensions.load(target)
	end)

	before_build(function(target)
		import("toast.extensions")
		extensions.build(target)
	end)

	after_build(function(target)
		import("toast.extensions")
		if target:is_binary() then
			extensions.copy_binaries(target)
		end
	end)

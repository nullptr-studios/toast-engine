--[[
 * @file tests.lua
 * @author Xein
 * @date 14 Dec 2026
 * @brief The toast.tests rule: a test executable for a module or extension
]]

--- Turns a target into a test executable for the module next to it
---
--- The target becomes a binary that isn't built by default (run
--- `xmake build -g tests` or name it), lands in the "tests" group, and keeps
--- `assert` on in release because NDEBUG is undefined. src/ and tests/ are
--- added to the include path when they exist.
---
--- Tests either link the extension or compile some of its sources directly. In the
--- second case the export macro would expand to dllimport and nothing would
--- link, so the rule defines `<NS>_API` as empty unless the test depends on a
--- toast.extension target. After a build, the extension DLLs it depends on are
--- copied next to the test so it runs without touching PATH.
---@usage
--- target("my_extension_tests")
---     add_rules("toast.tests")
---     add_deps("my_extension")
---     add_files("tests/**.cpp")
rule("toast.tests")
	add_deps("toast.sdk", "toast.extensions", "toast.symbols")

	on_load(function(target)
		if not target:get("kind") then
			target:set("kind", "binary")
		end
		if target:get("default") == nil then
			target:set("default", false)
		end
		if not target:get("group") then
			target:set("group", "tests")
		end
		-- tests use assert so keep it on in every mode
		target:add("undefines", "NDEBUG")
		for _, dir in ipairs({ "src", "tests" }) do
			if os.isdir(path.join(target:scriptdir(), dir)) then
				target:add("includedirs", path.join(target:scriptdir(), dir))
			end
		end
	end)

	-- sources compiled into the test need an empty export macro unless it links the extension itself
	on_config(function(target)
		import("toast.manifest")

		local m = manifest.read(target:scriptdir())
		if not m or not m.namespace then
			return
		end
		for _, dep in ipairs(target:orderdeps()) do
			if dep:rule("toast.extension") then
				return
			end
		end
		target:add("defines", m.namespace:upper() .. "_API=")
	end)

	after_build(function(target)
		for _, dep in ipairs(target:orderdeps()) do
			local file = dep:targetfile()
			if dep:rule("toast.extension") and path.directory(path.absolute(file)) ~= path.absolute(target:targetdir()) then
				os.cp(file, target:targetdir())
			end
		end
	end)

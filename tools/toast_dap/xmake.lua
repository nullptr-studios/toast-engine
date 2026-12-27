--[[
 * @file xmake.lua
 * @author Xein
 * @date 24 Dec 2026
 * @brief toast-dap
]]

add_requires("nlohmann_json", "asio", "toml++")

local function toast_dap_target(name, main)
	target(name, function()
		set_kind("binary")
		add_files(main, "src/*.cpp|main.cpp")
		add_includedirs("src")
		add_deps("toast-types")
		add_packages("nlohmann_json", "asio", "toml++")
		add_defines("ASIO_STANDALONE", "ASIO_NO_DEPRECATED")
		if is_plat("windows") then
			add_syslinks("ws2_32", "mswsock")
		elseif is_plat("linux") then
			add_syslinks("pthread")
		end
	end)
end

toast_dap_target("toast_dap", "src/main.cpp")
target("toast_dap", function()
	set_group("tools")
	set_basename("toast-dap")
	if is_plat("windows") then
		add_files("src/icon.rc")
		add_includedirs("$(projectdir)/icons/ico")
	end
end)

toast_dap_target("toast_dap_checks", "checks/*.cpp")
target("toast_dap_checks", function()
	set_group("tests")
	set_default(false)
	set_targetdir("$(builddir)/$(plat)/$(arch)/$(mode)/tests")
	add_tests("default")
	add_includedirs("checks")
	add_defines('TOAST_PONG_EXAMPLE="' .. path.join(os.projectdir(), "docs/examples/pong"):gsub("\\", "/") .. '"')
end)

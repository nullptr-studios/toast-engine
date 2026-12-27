--[[
 * @file xmake.lua
 * @author Xein
 * @date 28 Nov 2026
 * @brief The log server and its checks binary, both share every source but main
]]

add_requires("protobuf-cpp", { configs = { cxxflags = (is_plat("windows") and "/D" or "-D") .. "TOAST_PROTOBUF_CXX20" } })
add_requires("asio", "libcurl", "zlib", "nlohmann_json")

local function log_server_target(name, main)
	target(name, function()
		set_kind("binary")
		set_group("tools")
		add_rules("protobuf.cpp")
		add_files(main, "src/server.cpp", "src/storage.cpp", "src/upload.cpp")
		add_files("$(projectdir)/protos/logging.proto")
		add_includedirs("src")
		add_deps("toast-types")
		add_packages("protobuf-cpp", "asio", "libcurl", "zlib", "nlohmann_json")
		add_defines("ASIO_STANDALONE", "ASIO_NO_DEPRECATED")
		if is_plat("windows") then
			add_defines("NOGDI")
			add_syslinks("ws2_32", "mswsock", "crypt32", "advapi32", "wldap32", "normaliz", "shell32")
		end
	end)
end

-- built by default: the editor starts it from the SDK, and without it the Logs panel stays empty
log_server_target("log_server", "src/main.cpp")
if is_plat("windows") then
	target("log_server", function()
		add_ldflags("/SUBSYSTEM:WINDOWS", "/ENTRY:mainCRTStartup", { force = true })
		add_files("src/icon.rc")
		add_includedirs("$(projectdir)/icons/ico")
	end)
end

log_server_target("log_server_checks", "checks/checks.cpp")
target("log_server_checks", function()
	set_default(false)
	set_targetdir("$(builddir)/$(plat)/$(arch)/$(mode)/tests")
end)

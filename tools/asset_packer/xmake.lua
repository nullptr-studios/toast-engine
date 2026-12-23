--[[
 * @file xmake.lua
 * @author Xein
 * @date 10 Dec 2026
 * @brief The toast_pack static library and its command-line tools (packer, unpacker, pack_viewer)
]]

add_requires("lz4", "indicators")

target("toast-pack", function()
	set_kind("static")
	if not is_plat("windows", "mingw") then
		add_cxflags("-fPIC")
	end
	set_default(false)
	set_targetdir("$(builddir)/$(plat)/$(arch)/$(mode)/lib")
	set_basename("toast_pack")
	add_files("pack/src/*.cpp")
	add_includedirs("pack/include", { public = true })
	add_packages("lz4", { public = true })
	add_deps("toast-types", { public = true })
end)

for _, tool in ipairs({ "packer", "unpacker", "pack_viewer" }) do
	target(tool, function()
		set_kind("binary")
		set_group("tools")
		set_default(false)
		add_files("src/" .. tool .. ".cpp")
		add_includedirs("src")
		add_deps("toast-pack")
		add_packages("indicators")
	end)
end

--[[
 * @file xmake.lua
 * @author Xein
 * @date 27 Nov 2026
 * @brief The toast-engine shared library and the header-only toast-types target
]]

-- tracy is a dll so extension zones are not lost
add_requires("glm", { configs = { on_demand = true } })
add_requires("tracy v0.15.0", { configs = { on_demand = true, shared = true } })
-- private to the engine
add_requires("toml++", "nlohmann_json", "lz4", "sqlite3", "cpptrace", "asio", "libsdl3")
add_requires("lua 5.4.x", "luabridge3")
add_requires("protobuf-cpp", { configs = { cxxflags = (is_plat("windows") and "/D" or "-D") .. "TOAST_PROTOBUF_CXX20" } })
add_requireconfs("protobuf-cpp.abseil", { configs = { cxx_standard = "20" } })

target("toast-types", function()
	set_kind("headeronly")
	add_includedirs("src", { public = true })
	add_headerfiles("src/(toast/types.hpp)")
end)

target("toast-engine", function()
	set_kind("shared")
	set_basename("toast_engine")

	if is_plat("windows") then
		add_linkdirs("$(builddir)/$(plat)/$(arch)/$(mode)/lib", { public = true })
		after_link(function(target)
			local lib = path.join(target:targetdir(), "lib")
			os.mkdir(lib)
			for _, ext in ipairs({ ".lib", ".exp" }) do
				local file = path.join(target:targetdir(), target:basename() .. ext)
				if os.isfile(file) then
					os.mv(file, path.join(lib, path.filename(file)))
				end
			end
		end)
	end

	add_rules("toast.public_headers", "toast.reflect", "protobuf.cpp")
	set_values("toast.api_macro", "TOAST_API")
	-- headers with nothing to export are public through an `@api TOAST_API` line in their file comment
	set_values("toast.module", "engine")
	set_values("toast.namespace", "toast")
	set_values("toast.register_fn", "registerEngineTypes")

	add_files("src/**.cpp")
	add_files("$(projectdir)/protos/*.proto")
	add_files("$(projectdir)/tools/toast_dap/src/dap_stream.cpp")
	add_includedirs("$(projectdir)/tools/toast_dap/src")
	add_includedirs("src")
	set_pcxxheader("pch.h")

	add_defines("TOAST_EXPORT")
	-- extensions are built in the same mode as the engine that loads them
	add_defines("TOAST_BUILD_MODE=\"$(mode)\"")

	add_deps("toast-types", { public = true })
	add_deps("toast-pack", "reflection_generator")

	-- a system package can put /usr/lib in the search path, and -llua would pick the system's Lua over ours
	add_packages("lua")
	add_packages("glm", "tracy", "toml++", "nlohmann_json", { public = true })
	if is_plat("windows") then
		add_defines("TRACY_IMPORTS", { public = true })
		add_links("TracyClient")
	end
	add_packages("lz4", "sqlite3", "cpptrace", "asio", "libsdl3", "luabridge3", "protobuf-cpp")

	if is_plat("windows") then
		add_syslinks("user32", "shell32", "ole32", "dbghelp", "ws2_32")
	elseif is_plat("linux") then
		add_syslinks("dl", "pthread")
		add_rules("utils.bin2c", { extensions = { ".png" }, nozeroend = true })
		add_files("$(projectdir)/icons/png/player_256.png")
		add_defines("TOAST_WINDOW_ICON")
		add_rpathdirs("$ORIGIN")
		add_shflags("-Wl,-soname,libtoast_engine.so", { force = true })
	end

	after_build(function(target)
		for _, pkg in pairs(target:pkgs()) do
			for _, dll in ipairs(os.files(path.join(pkg:installdir(), "bin", "*.dll"))) do
				os.cp(dll, target:targetdir())
			end
		end

		import("toast.sdk", { alias = "toast_sdk" })
		toast_sdk.copy_shared_libs(target, target:targetdir())

		-- same layout as an installed sdk
		os.cp(path.join(os.projectdir(), ".clang-format"), target:targetdir())
		local paths = target:data("toast.reflect.paths")
		if paths and os.isfile(paths.database) then
			os.cp(paths.database, path.join(target:targetdir(), "reflect", "engine.json"))
		end

		-- the shipped Lua stubs describe the engine's own types only; extensions and games ship
		-- theirs as <namespace>.types.d.lua, so these are refreshed from this build every time
		local lua_dir = path.join(os.scriptdir(), "assets", "lua")
		for _, stub in ipairs(paths and { paths.lua_stubs, paths.event_stubs } or {}) do
			local dst = path.join(lua_dir, path.filename(stub))
			if os.isfile(stub) and io.readfile(stub) ~= (os.isfile(dst) and io.readfile(dst) or nil) then
				os.cp(stub, dst)
			end
		end
	end)

	-- Install produces the SDK every extension builds against:
	--   (root)    toast_engine.dll and the DLLs of every package it uses, at the top like
	--             the build folder, so the editor accepts either as an SDK
	--   lib/      the import library, plus TracyClient.lib
	--   pdb/      the engine's debug symbols
	--   include/  the public header mirror, the FFI C headers, and the headers of
	--             the packages that appear in our public API (glm, tracy, toml++, json)
	--   reflect/  engine.json, the engine's reflection database
	--   xmake/    the toast rules, plus tracy_defines.txt for toast.sdk to replay
	--   assets/   engine assets, including the Lua stubs
	on_install(function(target)
		local sdk = target:installdir()
		local root = target:scriptdir()

		os.mkdir(sdk)
		os.mkdir(path.join(sdk, "lib"))
		os.cp(target:targetfile(), sdk)
		if target:symbolfile() and os.isfile(target:symbolfile()) then
			os.mkdir(path.join(sdk, "pdb"))
			os.cp(target:symbolfile(), path.join(sdk, "pdb"))
		end
		-- after_link moved it there
		local implib = path.join(target:targetdir(), "lib", target:basename() .. ".lib")
		if os.isfile(implib) then
			os.cp(implib, path.join(sdk, "lib"))
		end

		os.cp(path.join(root, "include", "*"), path.join(sdk, "include") .. "/")
		os.cp(path.join(root, "src", "toast", "ffi"), path.join(sdk, "include", "toast") .. "/")
		for _, name in ipairs({ "glm", "tracy", "toml++", "nlohmann_json" }) do
			local pkg = target:pkg(name)
			if pkg then
				for _, dir in ipairs(table.wrap(pkg:get("sysincludedirs") or pkg:get("includedirs"))) do
					os.cp(path.join(dir, "*"), path.join(sdk, "include") .. "/")
				end
			end
		end

		local tracy = target:pkg("tracy")
		if tracy then
			io.writefile(path.join(sdk, "xmake", "tracy_defines.txt"), table.concat(table.wrap(tracy:get("defines")), "\n"))
			for _, dir in ipairs(table.wrap(tracy:get("linkdirs"))) do
				for _, lib in ipairs(os.files(path.join(dir, "*.lib"))) do
					os.cp(lib, path.join(sdk, "lib"))
				end
			end
		end

		-- runtime dlls the engine needs next to it
		for _, pkg in pairs(target:pkgs()) do
			for _, dll in ipairs(os.files(path.join(pkg:installdir(), "bin", "*.dll"))) do
				os.cp(dll, sdk)
			end
		end

		import("toast.sdk", { alias = "toast_sdk" })
		toast_sdk.copy_shared_libs(target, sdk)

		local paths = target:data("toast.reflect.paths")
		if paths and os.isfile(paths.database) then
			os.mkdir(path.join(sdk, "reflect"))
			os.cp(paths.database, path.join(sdk, "reflect", "engine.json"))
		end

		if os.isdir(path.join(root, "assets")) then
			os.cp(path.join(root, "assets"), sdk)
		end
		-- xmake/scripts is for working on the engine, the SDK does not need it
		os.cp(path.join(os.projectdir(), "xmake", "*|scripts"), path.join(sdk, "xmake") .. "/")
		-- extensions without a .clang-format of their own are formatted with this one
		os.cp(path.join(os.projectdir(), ".clang-format"), sdk)
	end)
end)

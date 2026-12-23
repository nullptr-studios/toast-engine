--[[
 * @file examples.lua
 * @brief `xmake docs examples`: build every tutorial project in docs/examples against an engine SDK.
 *
 *     TOAST_SDK=build/sdk xmake docs --os=linux examples [names...]
 *
 * Each example is an ordinary standalone extension project (an xmake.lua and a
 * .toast manifest), built exactly the way you'd build your own extension. An
 * example can opt out of a platform or require a tool through an optional
 * docs-example.lua next to its xmake.lua, holding one table:
 *
 *     { platforms = { "windows" }, requires = { "nvcc" } }
 *
 * A missing tool means "skip", not "fail". That's how the DirectX 12 and CUDA
 * examples stay out of the way on machines that can't build them.
 *
 * A game project (a .toast at the top, its C++ in lib/xmake.lua) is built from
 * lib/, the way the editor builds it when the project opens. Its docs-example.lua
 * goes next to the .toast.
]]

import("docs.common", { rootdir = path.join(os.scriptdir(), "..") })

--- Whether an executable is on PATH. find_program() with a do-nothing check
--- accepts any name, so `requires` never skipped anything.
--- @param tool string  Program name without extension.
--- @return boolean
function on_path(tool)
	local exe = is_host("windows") and (tool .. ".exe") or tool
	for _, dir in ipairs(path.splitenv(os.getenv("PATH") or "")) do
		if os.isfile(path.join(dir, exe)) then
			return true
		end
	end
	return false
end

---@param args string[] example folder names (default: all)
---@param opt table { os }
---@return integer number of failed builds
function main(args, opt)
	local sdk = os.getenv("TOAST_SDK")
	if not sdk or #sdk == 0 then
		raise("set TOAST_SDK to an installed engine SDK (xmake install -o <dir> toast-engine)")
	end
	local host = opt.os or (os.host() == "windows" and "windows" or "linux")
	local mode = os.getenv("TOAST_EXAMPLES_MODE") or "release"

	local wanted, any = {}, false
	for _, a in ipairs(args or {}) do
		wanted[a] = true
		any = true
	end

	local built, skipped, failed = {}, {}, {}
	local examples = path.join(common.root(), "docs", "examples")
	local projects = os.files(path.join(examples, "*", "xmake.lua"))
	-- game projects keep their C++ in lib/, with the manifest one folder up
	-- (the toast.extension rule looks there by itself). Their manifest's
	-- dependencies are built into lib/build/deps by the same rule.
	for _, file in ipairs(os.files(path.join(examples, "*", "lib", "xmake.lua"))) do
		if #os.files(path.join(path.directory(path.directory(file)), "*.toast")) > 0 then
			table.insert(projects, file)
		end
	end
	table.sort(projects)
	for _, file in ipairs(projects) do
		local dir = path.directory(file)
		local root = path.filename(dir) == "lib" and path.directory(dir) or dir
		local name = path.filename(root)
		if not any or wanted[name] then
			local meta = os.isfile(path.join(root, "docs-example.lua")) and io.load(path.join(root, "docs-example.lua")) or {}

			local reason
			if meta.platforms and not table.contains(meta.platforms, host) then
				reason = "not built on " .. host
			end
			for _, tool in ipairs(meta.requires or {}) do
				if not reason and not on_path(tool) then
					reason = "needs " .. tool
				end
			end

			if reason then
				table.insert(skipped, name .. " (" .. reason .. ")")
			else
				cprint("${bright}-- %s", name)
				-- a failing example shouldn't stop the others; collect and report at the end
				local ok = try {
					function()
						-- -P: without it xmake walks up to the engine's own xmake.lua and builds that instead
						-- -p: from Git Bash or MSYS, xmake's default platform is msys, where
						-- the engine's packages (SDL, abseil) don't install
						os.execv("xmake", { "f", "-P", ".", "-y", "-p", host, "-m", mode }, { curdir = dir })
						os.execv("xmake", { "build", "-P", ".", "-y" }, { curdir = dir })
						return true
					end,
				}
				table.insert(ok and built or failed, name)
			end
		end
	end

	print("   built: " .. (#built > 0 and table.concat(built, ", ") or "none"))
	if #skipped > 0 then
		print("   skipped: " .. table.concat(skipped, "; "))
	end
	if #failed > 0 then
		print("   FAILED: " .. table.concat(failed, ", "))
	end
	return #failed
end

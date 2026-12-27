--[[
 * @file format.lua
 * @author Xein
 * @date 10 Dec 2026
 * @brief The toast.format rule: runs clang-format on a target's sources before it builds
]]

local extensions = { [".cpp"] = true, [".hpp"] = true, [".h"] = true, [".inl"] = true, [".cc"] = true, [".cxx"] = true }

local function _skipped(file)
	local f = file:gsub("\\", "/")
	return f:find("/external/", 1, true) or f:find("/generated/", 1, true) or f:find("/build/", 1, true)
end

--- Formats a target's C++ sources with clang-format before each build
---
--- It uses the .clang-format at the project root and covers the target's own
--- source files plus every C++ file under `toast.format_dirs`, so headers get
--- formatted too. Files under external/, generated/ and build/ are left alone.
---
--- toast.extension pulls this rule in, so every extension is formatted unless it
--- opts out with `set_values("toast.format", false)`. Set TOAST_NO_FORMAT to any
--- value to turn it off for every target in one build (handy when a diff should
--- stay minimal).
---
--- The style comes from the .clang-format at the project root. An extension without
--- one uses the engine's, which the SDK ships at its top level.
---
--- Only files modified since the last run are formatted. A stamp file in the
--- target's autogen folder remembers when that was. If clang-format isn't
--- installed you get a warning and the build carries on.
---@value toast.format boolean false skips formatting for this target, default true
---@value toast.format_dirs string[] Folders to walk besides the target's sources, default "src"
rule("toast.format")
	before_build(function(target)
		import("lib.detect.find_tool")
		import("core.base.option")

		if os.getenv("TOAST_NO_FORMAT") or target:values("toast.format") == false then
			return
		end

		-- the project's own style, or the engine's from the sdk
		local style = path.join(os.projectdir(), ".clang-format")
		if not os.isfile(style) then
			local sdk = os.getenv("TOAST_SDK") or ""
			style = path.join(sdk, ".clang-format")
			if #sdk == 0 or not os.isfile(style) then
				return
			end
		end
		-- xmake remembers a failed search, so look again in case it was installed since
		local tool = find_tool("clang-format") or find_tool("clang-format", { force = true })
		if not tool then
			wprint("clang-format was not found, the sources are not formatted")
			return
		end

		local files = {}
		local seen = {}
		local function add(file)
			file = path.absolute(file)
			if not seen[file] and extensions[path.extension(file):lower()] and not _skipped(file) then
				seen[file] = true
				table.insert(files, file)
			end
		end
		for _, file in ipairs(target:sourcefiles()) do
			add(file)
		end
		for _, dir in ipairs(table.wrap(target:values("toast.format_dirs") or "src")) do
			for _, file in ipairs(os.files(path.join(target:scriptdir(), dir, "**"))) do
				add(file)
			end
		end

		-- only what changed since the last run
		local stamp = path.join(target:autogendir(), "format.stamp")
		local last = os.isfile(stamp) and os.mtime(stamp) or 0
		local pending = {}
		for _, file in ipairs(files) do
			if os.mtime(file) > last then
				table.insert(pending, file)
			end
		end
		if #pending == 0 then
			return
		end

		-- Several targets of one project often share a source folder (an extension and its tests), and
		-- xmake runs their before_build scripts in parallel. Two clang-format processes writing the same
		-- file fail with "permission denied", so formatting is serialized per project with a lock file.
		local lockfile = path.join(os.projectdir(), ".xmake", "toast-format.lock")
		os.mkdir(path.directory(lockfile))
		local lock = io.openlock(lockfile)
		-- Those before_build scripts are coroutines in one xmake process, so a blocking lock() here
		-- stops the whole thread while the coroutine holding the lock is parked on clang-format:
		-- a deadlock on any build where several targets have files to format (a fresh build mode).
		-- trylock and os.sleep yield instead.
		while not lock:trylock() do
			os.sleep(50)
		end
		cprint("${dim}formatting %d file(s) of %s", #pending, target:name())
		-- Batches of 40 keep the command line under Windows' 32k character
		-- limit even with long absolute paths.
		local batch = 40
		local failed = false
		for i = 1, #pending, batch do
			local args = { "-i", "--style=file:" .. style }
			for j = i, math.min(i + batch - 1, #pending) do
				table.insert(args, pending[j])
			end
			-- a file open in another program can't be rewritten; that's worth a warning, not a failed build
			try {
				function() os.vrunv(tool.program, args) end,
				catch {
					function(errors)
						failed = true
						wprint("clang-format could not format some files of %s: %s", target:name(), tostring(errors))
					end
				}
			}
		end
		lock:unlock()
		lock:close()
		-- keep the stamp old after a failure so the files are tried again next build
		if not failed then
			io.writefile(stamp, "")
		end
	end)

-- xmake's own `check clang.tidy` stops at the first file with a finding, this one checks them all
task("tidy")
	set_category("plugin")
	on_run(function()
		import("core.base.option")
		import("lib.detect.find_tool")
		import("async.runjobs")
		import("utils.progress")

		local tool = find_tool("clang-tidy") or find_tool("clang-tidy", { force = true })
		if not tool then
			raise("clang-tidy was not found")
		end
		if not os.isfile("compile_commands.json") then
			raise("compile_commands.json is missing, run `xmake project -k compile_commands` first")
		end

		local files = {}
		for _, pattern in ipairs(option.get("files") or { "engine/src/**.cpp", "tools/**.cpp" }) do
			table.join2(files, os.files(pattern))
		end
		if #files == 0 then
			raise("no files to check")
		end

		local failed = {}
		runjobs("tidy", function(index, total, opt)
			local file = files[index]
			progress.show(opt.progress, "clang-tidy.analyzing %s", file)
			try {
				function() os.iorunv(tool.program, { "-p", ".", "--quiet", file }) end,
				catch {
					function(errors)
						local text = type(errors) == "table" and (errors.stdout or "") .. (errors.stderr or "") or ""
						if #text:trim() == 0 then
							text = tostring(errors)
						end
						table.insert(failed, file)
						progress.show_output("${color.error}%s:\n%s", file, text)
					end
				}
			}
		end, { total = #files, comax = tonumber(option.get("jobs")) or os.default_njob() })

		if #failed > 0 then
			table.sort(failed)
			raise("%d of %d files have findings:\n  %s", #failed, #files, table.concat(failed, "\n  "))
		end
		cprint("${color.success}%d files, no findings", #files)
	end)
	set_menu({
		usage = "xmake tidy [options] [files]",
		description = "Run clang-tidy on every source and list all the findings",
		options = {
			{ "j", "jobs", "kv", nil, "Number of files to check at once" },
			{ nil, "files", "vs", nil, "Files or patterns, default engine/src/**.cpp and tools/**.cpp" },
		},
	})

--[[
 * @file package_sdk.lua
 * @author Xein
 * @date 23 Dec 2026
 * @brief Zips a build folder into the SDK that extension authors and the editor download
 *
 *     xmake lua xmake/scripts/package_sdk.lua <build folder> <version> <output .zip>
 *
 * The build folder is build/<plat>/<arch>/<mode>, filled by the `layout` target
 * and the other targets: the player, toast_engine, the tools, include/, lib/,
 * assets/, protos/... Compiler intermediates are left out, and a version.txt
 * holding the version is added at the top.
 *
 * It needs `zip` or `7z`. On Windows xmake ships its own 7z.
]]

import("core.base.hashset")
import("utils.archive")

local SKIP_DIRS = hashset.of(".objs", ".deps", "autogen", "gens", "obj", "bin", "tests")
local SKIP_EXTENSIONS = hashset.of(".ilk", ".obj", ".o", ".d", ".tlog", ".idb")
local SKIP_PREFIXES = { "compile.", "toast-tests" }

--- Tells whether a file belongs in the SDK
---@param file string Path relative to the build folder
---@return boolean
local function wanted(file)
	local parts = path.split(file)
	local name = table.remove(parts)
	for _, dir in ipairs(parts) do
		if SKIP_DIRS:has(dir) then
			return false
		end
	end
	for _, prefix in ipairs(SKIP_PREFIXES) do
		if name:startswith(prefix) then
			return false
		end
	end
	-- the archive gets its own version.txt
	return not SKIP_EXTENSIONS:has(path.extension(name)) and file ~= "version.txt"
end

--- Zips the SDK
---@param folder string Build folder to zip
---@param version string Version written to version.txt
---@param output string Zip to write, an existing one is replaced
function main(folder, version, output)
	if not (folder and version and output) then
		raise("usage: xmake lua xmake/scripts/package_sdk.lua <build folder> <version> <output .zip>")
	end
	folder = path.absolute(folder)
	output = path.absolute(output)
	if not os.isdir(folder) then
		raise("build folder %s does not exist", folder)
	end

	local files = {}
	for _, file in ipairs(os.files(path.join(folder, "**"))) do
		file = path.relative(file, folder)
		if wanted(file) then
			table.insert(files, (file:gsub("\\", "/")))
		end
	end
	table.sort(files)
	if #files == 0 then
		raise("build folder %s has nothing to zip", folder)
	end

	-- both archivers add to an existing zip, so version.txt goes in first from a
	-- temporary folder and the build folder stays untouched
	os.tryrm(output)
	local temp = os.tmpfile() .. ".dir"
	io.writefile(path.join(temp, "version.txt"), version)
	archive.archive(output, { "version.txt" }, { curdir = temp, recurse = false, compress = "best" })
	os.tryrm(temp)
	archive.archive(output, files, { curdir = folder, recurse = false, compress = "best" })

	print("%s (%d files, %.1f MB)", output, #files, os.filesize(output) / 1e6)
end

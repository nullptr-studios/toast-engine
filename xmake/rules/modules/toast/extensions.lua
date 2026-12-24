--[[
 * @file extensions.lua
 * @author Xein
 * @date 14 Dec 2026
 * @brief Resolves, builds and links the extensions a target depends on
 *
 * This is the engine's small package manager. An extension's dependencies come from
 * two places: the `dependencies` list in its .toast manifest, and
 * get_toast_extension() calls in its xmake.lua. Each one is found as a folder
 * (a path, a checkout next to the project, or a git clone in build/deps/.src),
 * built with its own xmake config and installed into build/deps/<id>. The
 * target then gets the install's include, lib and DLLs.
]]

import("core.project.config")
import("core.base.scheduler")
import("toast.manifest")
import("toast.sdk")

local siblings = nil
local known = {}
local built = {}

local function depsdir()
	return path.join(os.projectdir(), "build", "deps")
end

-- add_toast_extensions stores each request as key path and url split by pipes
local function decode(value)
	local key, dir, url = value:match("^([^|]*)|([^|]*)|(.*)$")
	return { key = key, path = #dir > 0 and dir or nil, url = #url > 0 and url or nil }
end

-- the extension and its tests both get what the manifest depends on
local function requests(target)
	local list = {}
	local own = (target:rule("toast.extension") or target:rule("toast.tests")) and manifest.read(target:scriptdir())
	for _, dep in ipairs(own and own.dependencies or {}) do
		table.insert(list, { key = dep.url or dep.path, url = dep.url, path = dep.path, version = dep.version })
	end
	for _, value in ipairs(table.wrap(target:values("toast.extensions"))) do
		table.insert(list, decode(value))
	end
	return list
end

local function sibling_by_id(target, id)
	if not siblings then
		siblings = {}
		for _, dir in ipairs(os.dirs(path.join(os.projectdir(), "..", "*"))) do
			local m = manifest.read(dir)
			if m and m.id and not siblings[m.id] then
				siblings[m.id] = m.dir
			end
		end
	end
	return siblings[id]
end

local function source_for_url(target, url, version)
	local repo = manifest.repo_name(url)
	if known[repo] then
		return known[repo]
	end
	local sibling = path.join(os.projectdir(), "..", repo)
	if manifest.find(sibling) then
		return path.normalize(path.absolute(sibling))
	end
	local clone = path.join(depsdir(), ".src", repo)
	if not manifest.find(clone) then
		cprint("${dim}toast: cloning %s", url)
		os.tryrm(clone)
		os.mkdir(path.directory(clone))
		local args = { "clone", "--quiet", url, clone }
		if version and version ~= "latest" then
			table.insert(args, 2, "--branch")
			table.insert(args, 3, version)
		end
		local code = os.execv("git", args, { try = true })
		if code ~= 0 or not manifest.find(clone) then
			raise("toast: could not clone %s into %s", url, clone)
		end
	end
	return clone
end

local function source_for_dependency(target, dep)
	if dep.path then
		if not manifest.find(dep.path) then
			raise("toast: %s has no manifest (a .toast file with an `id`)", dep.path)
		end
		return path.normalize(dep.path)
	end
	return source_for_url(target, dep.url, dep.version)
end

local function source_for(target, request, own)
	if request.path or request.url then
		return source_for_dependency(target, request)
	end
	local id = request.key
	local sibling = sibling_by_id(target, id)
	if sibling then
		return sibling
	end
	for _, dep in ipairs(own.dependencies) do
		local dir = source_for_dependency(target, dep)
		if manifest.load(dir).id == id then
			return dir
		end
	end
	raise("toast: %s not found, no checkout next to %s has it and the manifest does not list it, "
		.. "pass a path or url to get_toast_extension", id, os.projectdir())
end

local function entry(m, installdir)
	return {
		id = m.id,
		namespace = m.namespace,
		library = m.library,
		installdir = installdir,
		includedir = path.join(installdir, "include"),
		libdir = path.join(installdir, "lib"),
		bindir = path.join(installdir, "bin"),
	}
end

-- installs the engine passed with toast_deps already built in dependency order
local function provided()
	local deps = config.get("toast_deps")
	local list = {}
	if deps and #deps > 0 then
		for _, dir in ipairs(deps:split(";")) do
			local m = manifest.load(dir)
			local e = entry(m, path.absolute(dir))
			e.provided = true
			table.insert(list, e)
		end
	end
	return list
end

--- Works out every extension a target needs, in dependency order
---@param target target The xmake target
---@return table[] Entries with id, namespace, library, installdir, includedir, libdir, bindir, and for things we build ourselves source and closure
function resolve(target)
	local own = manifest.read(target:scriptdir()) or { dependencies = {} }
	local given = provided()
	local by_id = {}
	local ordered = {}

	local function push(e)
		if not by_id[e.id] then
			by_id[e.id] = e
			table.insert(ordered, e)
		end
	end

	-- the engine already resolved the whole closure
	if #given > 0 and target:rule("toast.extension") then
		for _, e in ipairs(given) do
			push(e)
		end
	end

	-- walk() is a depth-first visit. Each manifest's dependencies are walked
	-- before the manifest itself is pushed, so `ordered` ends up with every
	-- extension after the ones it needs (a topological order). `closure` is the
	-- full set of installs an extension needs, which build_one() passes as
	-- --toast_deps so the dependency's own build doesn't resolve everything
	-- again. `stack` holds the chain of extensions being walked right now; meeting
	-- one of them again (the extension being built included) is a dependency cycle,
	-- which isn't allowed, so the build stops with the chain in the message.
	local stack = {own.id}
	local function walk(source)
		local m = manifest.load(source)
		known[path.filename(source)] = known[path.filename(source)] or source
		-- a target asking for its own extension directly (tests next to it) isn't a cycle, there's nothing to build
		if #stack == 1 and m.id == own.id then
			return nil
		end
		for i, id in ipairs(stack) do
			if id == m.id then
				local chain = {}
				for j = i, #stack do
					table.insert(chain, stack[j])
				end
				table.insert(chain, m.id)
				raise("toast: dependency cycle: %s. Extensions can't depend on each other, remove one of the links", table.concat(chain, " -> "))
			end
		end
		if by_id[m.id] then
			return by_id[m.id]
		end
		table.insert(stack, m.id)
		local closure = {}
		for _, link in ipairs(m.dependencies) do
			local dep = walk(source_for_dependency(target, link))
			if dep then
				for _, inner in ipairs(dep.closure) do
					table.insert(closure, inner)
				end
				table.insert(closure, dep)
			end
		end
		local e = entry(m, path.join(depsdir(), m.id))
		e.source = source
		e.closure = table.unique(closure)
		table.remove(stack)
		push(e)
		return e
	end

	-- When the engine passed --toast_deps, it already resolved and built the
	-- whole closure for us. Use those installs and don't walk anything.
	-- Tests and game code still walk what isn't in that list.
	for _, request in ipairs(requests(target)) do
		local found = nil
		for _, e in ipairs(given) do
			if e.id == request.key then
				found = e
			end
		end
		if found then
			push(found)
		elseif not (#given > 0 and target:rule("toast.extension")) then
			walk(source_for(target, request, own))
		end
	end
	return ordered
end

--- Resolves the dependencies and adds their include folders, link folders and
--- libraries to the target, and defines each dependency's export macro: dllimport
--- on Windows, default visibility elsewhere
---@param target target The xmake target
function load(target)
	local list = resolve(target)
	target:data_set("toast.extensions", list)
	for _, e in ipairs(list) do
		target:add("includedirs", e.includedir)
		target:add("linkdirs", e.libdir)
		target:add("links", e.library)
		if target:is_plat("windows") then
			target:add("defines", e.namespace:upper() .. "_API=__declspec(dllimport)")
		else
			target:add("linkdirs", e.bindir)
			target:add("defines", e.namespace:upper() .. "_API=__attribute__((visibility(\"default\")))")
		end
	end
end

--- Looks up one resolved dependency by id (see get_toast_extension)
---@param target target The xmake target
---@param id string The extension id, for example "com.toast.input"
---@return table|nil The entry from resolve()
function get(target, id)
	for _, e in ipairs(table.wrap(target:data("toast.extensions"))) do
		if e.id == id then
			return e
		end
	end
end

local function newest(dir)
	local latest = 0
	for _, file in ipairs(os.files(path.join(dir, "*"))) do
		latest = math.max(latest, os.mtime(file))
	end
	for _, sub in ipairs({ "src", "include", "assets", "protos", "external" }) do
		for _, file in ipairs(os.files(path.join(dir, sub, "**"))) do
			latest = math.max(latest, os.mtime(file))
		end
	end
	return latest
end

-- Up-to-date check: the stamp file holds the exact configure command line
-- that produced the install. The build is skipped when that line matches and
-- the stamp is newer than every input: the dependency's own files, the
-- engine import library, and the stamps of everything in its closure. A change
-- anywhere down the chain makes the stamp older than its inputs, so the
-- rebuild ripples up in order.
--
-- The build itself is three child xmake runs (configure, build, install).
-- XMAKE_CONFIGDIR keeps their configuration away from ours, and the output
-- goes to a log that is shown (its last 3000 characters) when a step fails.
-- each dependency gets its own config and build folder so its checkout keeps its own setup
-- objects stay inside the dependency tree since msvc fails on long object paths
local function build_one(target, e)
	local sdkdir = sdk.dir()
	local root = path.join(depsdir(), ".config", e.id)
	local builddir = path.join(e.source, "build", ".toast", path.filename(os.projectdir()))
	local stamp = path.join(e.installdir, ".toast_stamp")
	local closure = {}
	for _, inner in ipairs(e.closure) do
		table.insert(closure, inner.installdir)
	end
	local args = {
		"f", "-y", "-P", e.source,
		"-p", config.get("plat"), "-a", config.get("arch"), "-m", config.get("mode"),
		"-o", builddir,
		"--toast_sdk=" .. sdkdir,
		"--toast_deps=" .. table.concat(closure, ";"),
		"--toast_bin=",
	}
	local signature = table.concat(args, " ")

	local inputs = newest(e.source)
	inputs = math.max(inputs, os.isfile(path.join(sdkdir, "lib", "toast_engine.lib")) and os.mtime(path.join(sdkdir, "lib", "toast_engine.lib")) or 0)
	for _, inner in ipairs(e.closure) do
		local inner_stamp = path.join(inner.installdir, ".toast_stamp")
		inputs = math.max(inputs, os.isfile(inner_stamp) and os.mtime(inner_stamp) or 0)
	end
	if os.isfile(stamp) and io.readfile(stamp) == signature and os.mtime(stamp) >= inputs then
		return
	end

	cprint("${dim}toast: building %s from %s", e.id, e.source)
	local log = path.join(root, "build.log")
	os.mkdir(root)
	os.tryrm(log)
	local opt = {
		curdir = e.source,
		stdout = log,
		stderr = log,
		try = true,
		envs = {
			XMAKE_CONFIGDIR = root,
			TOAST_SDK = sdkdir,
			XMAKE_THEME = "plain",
			XMAKE_COLORTERM = "nocolor",
		},
	}
	for _, step in ipairs({ args, { "build", "-y", "-P", e.source }, { "install", "-y", "-P", e.source, "-o", e.installdir } }) do
		if os.execv("xmake", step, opt) ~= 0 then
			local output = os.isfile(log) and io.readfile(log) or ""
			raise("toast: building %s failed (full log in %s)\n%s", e.id, log, output:sub(-3000))
		end
	end
	if not manifest.find(e.installdir) then
		raise("toast: building %s installed nothing into %s (full log in %s)", e.id, e.installdir, log)
	end
	io.writefile(stamp, signature)
end

--- Builds every dependency that we resolved from source, once per xmake run
---
--- Targets build in parallel coroutines, and two of them may share a
--- dependency, so the whole pass holds one scheduler lock.
---@param target target The xmake target
function build(target)
	scheduler.co_lock("toast.extensions")
	for _, e in ipairs(table.wrap(target:data("toast.extensions"))) do
		if e.source and not built[e.installdir] then
			build_one(target, e)
			built[e.installdir] = true
		end
	end
	scheduler.co_unlock("toast.extensions")
end

--- Copies every dependency's DLLs next to the target
---@param target target The xmake target
function copy_binaries(target)
	for _, e in ipairs(table.wrap(target:data("toast.extensions"))) do
		os.trycp(path.join(e.bindir, "*.dll"), target:targetdir())
	end
end

/**
 * @file sources.cpp
 * @ingroup api_extensions
 */

#include "sources.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <iterator>
#include <ranges>
#include <sstream>
#include <toast/log.hpp>
#include <toast/process.hpp>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace toast::extensions {

namespace git {

namespace _detail {
/**
 * @brief Runs git with `args` in `repo`, logging its output at trace level
 * @param repo Working directory
 * @param args Arguments after `git`
 * @return `true` if git started and exited with 0
 */
static auto run(const std::filesystem::path& repo, const std::vector<std::string>& args) -> bool {
	const auto code = process::run("git", args, {.cwd = repo, .env = {}, .on_line = [](std::string_view line) {
		                                             TOAST_TRACE("Git", "{}", line);
	                                             }});
	return code && *code == 0;
}

/**
 * @brief Turns a tag into the list of numbers in it, for ordering: `v1.10.2` gives `{1, 10, 2}`
 * @param tag Tag name
 * @return The numbers, compared lexicographically by latestTag()
 */
static auto versionKey(std::string_view tag) -> std::vector<i64> {
	std::vector<i64> key;
	usize i = 0;
	while (i < tag.size()) {
		if (std::isdigit(static_cast<unsigned char>(tag[i]))) {
			i64 value = 0;
			auto [end, ec] = std::from_chars(tag.data() + i, tag.data() + tag.size(), value);
			key.push_back(value);
			i = static_cast<usize>(end - tag.data());
		} else {
			++i;
		}
	}
	return key;
}
}

using namespace _detail;

auto clone(const std::string& url, const std::filesystem::path& folder) -> bool {
	std::error_code ec;
	std::filesystem::create_directories(folder.parent_path(), ec);
	TOAST_INFO("Extensions", "Cloning {}", url);
	return run(folder.parent_path(), {"clone", "--quiet", url, folder.string()});
}

auto fetch(const std::filesystem::path& repo) -> bool {
	return run(repo, {"fetch", "--quiet", "--tags", "--force", "origin"});
}

auto latestTag(const std::filesystem::path& repo) -> std::optional<std::string> {
	const auto tags = process::capture("git", {"tag", "--list"}, repo);
	if (!tags || tags->empty()) {
		return std::nullopt;
	}
	std::vector<std::string> list;
	std::stringstream stream(*tags);
	for (std::string line; std::getline(stream, line);) {
		if (!line.empty()) {
			list.push_back(line);
		}
	}
	if (list.empty()) {
		return std::nullopt;
	}
	return *std::ranges::max_element(list, {}, [](const std::string& t) { return versionKey(t); });
}

auto resolve(const std::filesystem::path& repo, const std::string& ref) -> std::optional<std::string> {
	return process::capture("git", {"rev-parse", "--verify", "--quiet", ref + "^{commit}"}, repo);
}

auto isTag(const std::filesystem::path& repo, const std::string& name) -> bool {
	return process::capture("git", {"rev-parse", "--verify", "--quiet", "refs/tags/" + name}, repo).has_value();
}

auto checkout(const std::filesystem::path& repo, const std::string& commit) -> bool {
	return run(repo, {"-c", "advice.detachedHead=false", "checkout", "--quiet", commit});
}

auto head(const std::filesystem::path& repo) -> std::optional<std::string> {
	return resolve(repo, "HEAD");
}

}

auto engineBuildMode() -> std::string {
#if defined(TOAST_BUILD_MODE)
	return TOAST_BUILD_MODE;
#elif defined(_DEBUG)
	return "debug";
#else
	return "releasedbg";
#endif
}

auto engineStamp(const std::filesystem::path& sdk) -> std::string {
	std::string stamp;
	for (const auto& file : {
	       sdk / "lib" / "toast_engine.lib",
	       sdk / "lib" / "libtoast_engine.so",
	       sdk / "lib" / "libtoast_engine.dylib",
	       sdk / "xmake" / "tracy_defines.txt",
	     }) {
		std::error_code ec;
		const auto time = std::filesystem::last_write_time(file, ec);
		if (!ec) {
			stamp += std::format("{}:{};", file.filename().string(), time.time_since_epoch().count());
		}
	}
	return stamp;
}

auto build(const BuildRequest& request) -> bool {
	auto on_line = [&](std::string_view line) {
		if (request.on_line) {
			request.on_line(line);
		}
		TOAST_TRACE("Build", "{}", line);
	};
	const process::Options options {
	  .cwd = request.source,
	  .env = {{"TOAST_SDK", request.sdk.string()}, {"XMAKE_THEME", "plain"}, {"XMAKE_COLORTERM", "nocolor"}},
	  .on_line = on_line,
	};

	// configure, build, install, stopping at the first failure. The toast_* options are read by the
	// toast.extension and toast.extensions xmake rules
	std::vector<std::string> configure {
	  "f",
	  "-y",
	  "-m",
	  request.mode,
	  "--toast_sdk=" + request.sdk.string(),
	  "--toast_deps=" + request.dependencies,
	  "--toast_bin=" + request.project_bin.string(),
	};
#if defined(_WIN32)
	configure.insert(configure.begin() + 2, {"-p", "windows", "-a", "x64"});
#endif

	// -P pins each run to the source folder: without it xmake walks up to the nearest xmake.lua, and a folder
	// dependency that sits inside another project (the docs examples inside the engine repo) would build that project
	const std::string project = request.source.string();
	for (auto args : {
	       configure,
	       request.rebuild ? std::vector<std::string> {"build", "-r"}
            : std::vector<std::string> {"build"},
	       std::vector<std::string> {"install", "-o", request.install.string()}
	}) {
		args.insert(args.begin() + 1, {"-P", project});
		const auto code = process::run("xmake", args, options);
		if (!code) {
			TOAST_ERROR("Extensions", "xmake could not be started, is it installed and in PATH?");
			return false;
		}
		if (*code != 0) {
			TOAST_ERROR("Extensions", "`xmake {}` failed in {} (exit code {})", args.front(), request.source.string(), *code);
			return false;
		}
	}
	return true;
}

auto libraryFileName(std::string_view name) -> std::string {
#if defined(_WIN32)
	return std::string(name) + ".dll";
#elif defined(__APPLE__)
	return "lib" + std::string(name) + ".dylib";
#else
	return "lib" + std::string(name) + ".so";
#endif
}

auto linkedLibraries(const std::filesystem::path& library) -> std::optional<std::vector<std::string>> {
#if defined(_WIN32)
	std::ifstream in(library, std::ios::binary);
	if (!in) {
		return std::nullopt;
	}
	const std::vector<char> image {std::istreambuf_iterator<char> {in}, std::istreambuf_iterator<char> {}};
	const auto read = [&]<typename T>(usize offset, T& out) {
		if (offset + sizeof(T) > image.size()) {
			return false;
		}
		std::memcpy(&out, image.data() + offset, sizeof(T));
		return true;
	};

	// PE walk: DOS header -> e_lfanew -> NT headers (64-bit only) -> section table. The import directory
	// is given as an RVA, so offset_of() maps RVAs to file offsets through the section that contains them.
	// Every read is bounds-checked against the file because a truncated build output shouldn't crash us
	IMAGE_DOS_HEADER dos {};
	IMAGE_NT_HEADERS64 nt {};
	if (!read(0, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || !read(static_cast<usize>(dos.e_lfanew), nt) ||
	    nt.Signature != IMAGE_NT_SIGNATURE || nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
		return std::nullopt;
	}
	const auto sections_at =
	    static_cast<usize>(dos.e_lfanew) + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) + nt.FileHeader.SizeOfOptionalHeader;
	const auto offset_of = [&](u32 rva) -> std::optional<usize> {
		for (u16 i = 0; i < nt.FileHeader.NumberOfSections; ++i) {
			IMAGE_SECTION_HEADER section {};
			if (!read(sections_at + (i * sizeof(IMAGE_SECTION_HEADER)), section)) {
				return std::nullopt;
			}
			const u32 size = std::max(section.Misc.VirtualSize, section.SizeOfRawData);
			if (rva >= section.VirtualAddress && rva < section.VirtualAddress + size) {
				return static_cast<usize>(rva - section.VirtualAddress + section.PointerToRawData);
			}
		}
		return std::nullopt;
	};

	// the import directory is an array of IMAGE_IMPORT_DESCRIPTOR ending with an all-zero entry; each
	// Name is the RVA of a NUL-terminated DLL name. A library with no imports has no directory at all
	std::vector<std::string> names;
	const auto& directory = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	if (directory.VirtualAddress == 0) {
		return names;
	}
	const auto first = offset_of(directory.VirtualAddress);
	if (!first) {
		return std::nullopt;
	}
	for (usize at = *first;; at += sizeof(IMAGE_IMPORT_DESCRIPTOR)) {
		IMAGE_IMPORT_DESCRIPTOR import {};
		if (!read(at, import)) {
			return std::nullopt;
		}
		if (import.Name == 0) {
			break;
		}
		const auto name_at = offset_of(import.Name);
		if (!name_at || *name_at >= image.size()) {
			return std::nullopt;
		}
		std::string name(image.data() + *name_at, strnlen(image.data() + *name_at, image.size() - *name_at));
		std::ranges::transform(name, name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		names.push_back(std::move(name));
	}
	return names;
#else
	(void)library;
	return std::nullopt;
#endif
}

Library::~Library() {
	unload();
}

Library::Library(Library&& other) noexcept : m_handle(other.m_handle), m_path(std::move(other.m_path)) {
	other.m_handle = nullptr;
}

auto Library::operator=(Library&& other) noexcept -> Library& {
	if (this != &other) {
		unload();
		m_handle = other.m_handle;
		m_path = std::move(other.m_path);
		other.m_handle = nullptr;
	}
	return *this;
}

auto Library::load(const std::filesystem::path& file, const std::filesystem::path& shadow) -> std::optional<Library> {
	// copy the whole bin folder, not just the library: its DLL dependencies and PDB have to sit next to
	// the copy for the loader and the debugger to find them. Copy errors are ignored per file; only a
	// missing library copy is fatal
	std::error_code ec;
	std::filesystem::create_directories(shadow, ec);
	for (const auto& entry : std::filesystem::directory_iterator(file.parent_path(), ec)) {
		if (entry.is_regular_file()) {
			std::filesystem::copy_file(
			    entry.path(), shadow / entry.path().filename(), std::filesystem::copy_options::overwrite_existing, ec
			);
		}
	}
	const auto copy = shadow / file.filename();
	if (!std::filesystem::exists(copy)) {
		TOAST_ERROR("Extensions", "Could not copy {} to {}", file.string(), shadow.string());
		return std::nullopt;
	}

	Library lib;
	lib.m_path = copy;
#if defined(_WIN32)
	// dependencies of the library are found next to it
	lib.m_handle =
	    LoadLibraryExW(copy.wstring().c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
	if (lib.m_handle == nullptr) {
		TOAST_ERROR("Extensions", "Could not load {} (error {})", copy.string(), GetLastError());
		return std::nullopt;
	}
#else
	lib.m_handle = dlopen(copy.c_str(), RTLD_NOW | RTLD_LOCAL);
	if (lib.m_handle == nullptr) {
		TOAST_ERROR("Extensions", "Could not load {}: {}", copy.string(), dlerror());
		return std::nullopt;
	}
#endif
	logging::invalidateBacktraceCache();
	return lib;
}

auto Library::entry() const -> const ExtensionEntry* {
	if (m_handle == nullptr) {
		return nullptr;
	}
	using Fn = const ExtensionEntry* (*)();
#if defined(_WIN32)
	auto fn = reinterpret_cast<Fn>(GetProcAddress(static_cast<HMODULE>(m_handle), "toast_extension_entry"));
#else
	auto fn = reinterpret_cast<Fn>(dlsym(m_handle, "toast_extension_entry"));
#endif
	return fn != nullptr ? fn() : nullptr;
}

void Library::unload() {
	if (m_handle == nullptr) {
		return;
	}
#if defined(_WIN32)
	FreeLibrary(static_cast<HMODULE>(m_handle));
#else
	dlclose(m_handle);
#endif
	m_handle = nullptr;
	logging::invalidateBacktraceCache();
}

}

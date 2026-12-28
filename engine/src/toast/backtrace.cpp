/**
 * @file backtrace.cpp
 * @ingroup api_diagnostics
 */

#include "backtrace.hpp"

#include "log.hpp"

#include <algorithm>
#include <cctype>
#include <cpptrace/basic.hpp>
#include <cpptrace/utils.hpp>
#include <filesystem>
#include <format>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#include <array>
#include <unordered_set>
// clang-format off
#include <windows.h>
#include <dbghelp.h>    // needs windows.h first
// clang-format on
#else
#include <dlfcn.h>
#include <execinfo.h>
#endif

namespace logging {

namespace _detail {

constexpr usize k_kept_frames = 16;    ///< Most lines formatBacktrace() keeps

// dbghelp is not thread safe and Tracy symbolizes heap callstacks through it
#if defined(_WIN32) && defined(TRACY_ENABLE) && defined(TOAST_TRACK_HEAP) && TOAST_HEAP_CALLSTACK_DEPTH > 0
#define TOAST_BACKTRACE_AVOID_DBGHELP
#endif

static std::mutex g_symbol_mutex;
static std::mutex g_cache_mutex;                                   ///< Guards the cache, its generation and the loaded-module set
static std::unordered_map<std::uintptr_t, std::string> g_cache;    ///< Formatted line per address
static u64 g_cache_generation = 0;                                 ///< A resolve that started before doesn't store a stale line
#ifdef _WIN32
static std::unordered_set<std::uintptr_t> g_symbol_loaded_modules;    ///< Bases we asked cpptrace to load symbols for

/**
 * @brief Calls @p use with every dbghelp session of this process
 *
 * We don't know which handle dbghelp was initialized with (cpptrace and Tracy
 * each pick their own), so after the current process handle we brute-force every
 * small handle value from 4 to 0x10000. Calls on handles that aren't dbghelp
 * sessions just fail. It's ugly, and it's the only way we found.
 */
template<typename F>
static void forEachDbghelpSession(const F& use) {
	use(GetCurrentProcess());
	constexpr std::uintptr_t k_max_handle = 0x10000;
	for (std::uintptr_t value = 4; value < k_max_handle; value += 4) {
		use(reinterpret_cast<HANDLE>(value));
	}
}

/**
 * @brief Unloads every module dbghelp has symbols loaded for, so rebuilt PDBs can be overwritten
 *
 * Log backtraces load PDBs, and dbghelp has to let go of an extension's before
 * the extension is rebuilt.
 */
static void unloadDbghelpSymbols() noexcept {
	forEachDbghelpSession([](HANDLE session) {
		std::vector<DWORD64> bases;
		SymEnumerateModules64(
		    session,
		    [](PCSTR, DWORD64 base, PVOID user) -> BOOL {
			    static_cast<std::vector<DWORD64>*>(user)->push_back(base);
			    return TRUE;
		    },
		    &bases
		);
		for (const DWORD64 base : bases) {
			SymUnloadModule64(session, base);
		}
	});
}
#endif

/// The loaded library or executable an address belongs to
struct Module {
	std::string path;           ///< Full path of the module file
	std::uintptr_t base = 0;    ///< Load address
};

/**
 * @brief Finds the module containing @p address
 * @param address  A code address
 * @return The module, or an empty path if none contains it
 */
static auto moduleOf(std::uintptr_t address) -> Module {
#ifdef _WIN32
	HMODULE handle = nullptr;
	if (!GetModuleHandleExA(
	        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	        reinterpret_cast<LPCSTR>(address),
	        &handle
	    )) {
		return {};
	}
	std::array<char, MAX_PATH> path {};
	const DWORD length = GetModuleFileNameA(handle, path.data(), MAX_PATH);
	if (length == 0) {
		return {};
	}
	return {.path = std::string(path.data(), length), .base = reinterpret_cast<std::uintptr_t>(handle)};
#else
	Dl_info info {};
	if (dladdr(reinterpret_cast<const void*>(address), &info) == 0 || info.dli_fname == nullptr) {
		return {};
	}
	return {.path = info.dli_fname, .base = reinterpret_cast<std::uintptr_t>(info.dli_fbase)};
#endif
}

#ifdef _WIN32
/**
 * @brief Loads the PDB of @p module from its own folder or the `pdb/` in it, if dbghelp didn't find one
 *
 * dbghelp tries the path in the DLL and its search path. An extension only holds
 * the name of its PDB, and the path in a downloaded SDK's DLLs is from the machine
 * that built them. For a DLL that's running it doesn't try the DLL's folder.
 *
 * @param module  A module dbghelp already knows
 */
static void loadNearbyPdb(const Module& module) {
	const auto folder = std::filesystem::path(module.path).parent_path();
	const std::wstring nearby = folder.wstring() + L";" + (folder / "pdb").wstring();
	forEachDbghelpSession([&](HANDLE session) {
		IMAGEHLP_MODULEW64 info {.SizeOfStruct = sizeof(IMAGEHLP_MODULEW64)};
		if (!SymGetModuleInfoW64(session, module.base, &info) || info.SymType == SymPdb) {
			return;
		}
		std::array<wchar_t, 4096> search_path {};
		SymGetSearchPathW(session, search_path.data(), static_cast<DWORD>(search_path.size()));
		SymSetSearchPathW(session, nearby.c_str());
		SymUnloadModule64(session, module.base);
		SymLoadModuleExW(session, nullptr, info.ImageName, nullptr, module.base, info.ImageSize, nullptr, 0);
		SymSetSearchPathW(session, search_path.data());
	});
}

/**
 * @brief Asks cpptrace to load symbols for @p module, once per module base
 *
 * An extension DLL loaded after the symbolizer started isn't known to dbghelp
 * until someone loads it explicitly, and invalidateBacktraceCache() makes it
 * forget every module.
 *
 * @param module  The module
 */
static void loadSymbolsOnce(const Module& module) {
	{
		std::lock_guard lock(g_cache_mutex);
		if (!g_symbol_loaded_modules.insert(module.base).second) {
			return;
		}
	}
	try {
		cpptrace::load_symbols_for_file(module.path);
		loadNearbyPdb(module);
	} catch (...) { (void)0; }
}
#endif

/**
 * @brief Resolves one address with cpptrace
 *
 * cpptrace writes " ?? " for a name it can't find. That comes back empty here,
 * so callers have one thing to look for.
 *
 * @param address  The address
 * @return The frame; its symbol is empty if nothing resolved
 */
static auto resolveFrame(std::uintptr_t address) -> cpptrace::stacktrace_frame {
	cpptrace::stacktrace resolved = cpptrace::raw_trace {{address}}.resolve();
	if (resolved.frames.empty()) {
		return {};
	}
	cpptrace::stacktrace_frame frame = std::move(resolved.frames.front());
	if (frame.symbol.find_first_not_of(" ?") == std::string::npos) {
		frame.symbol.clear();
	}
	return frame;
}

/**
 * @brief Formats one address as the best line we can get
 *
 * In order of preference: `function (file:line)`, `function (module+offset)`,
 * `module+offset`, and the bare hex address when no module owns it. With
 * Tracy heap callstacks on Windows we never touch dbghelp (it isn't thread
 * safe and Tracy uses it too), so only `module+offset` comes out.
 *
 * @param address  The address
 * @return The line
 */
static auto resolveLine(std::uintptr_t address) -> std::string {
	const Module module = moduleOf(address);
	if (module.path.empty()) {
		return std::format("{:#x}", address);
	}
	std::string module_location = std::format("{}+{:#x}", _detail::getOnlyName(module.path), address - module.base);
#ifdef TOAST_BACKTRACE_AVOID_DBGHELP
	return module_location;
#else
	const std::lock_guard symbols(g_symbol_mutex);
#ifdef _WIN32
	loadSymbolsOnce(module);
#endif
	const cpptrace::stacktrace_frame frame = resolveFrame(address);
	if (frame.symbol.empty()) {
		return module_location;
	}

	const std::string function = cpptrace::prune_symbol(frame.symbol);
	if (frame.filename.empty() || !frame.line.has_value()) {
		return std::format("{} ({})", function, module_location);
	}
	return std::format("{} ({}:{})", function, _detail::getOnlyName(frame.filename), frame.line.value());
#endif
}

/**
 * @brief resolveLine() with a cache in front
 *
 * The resolve runs without the lock (it can take milliseconds). The result
 * is only stored if no invalidation happened meanwhile, which the generation
 * counter tells us.
 *
 * @param address  The address
 * @return The line
 */
static auto cachedLine(std::uintptr_t address) -> std::string {
	u64 generation = 0;
	{
		std::lock_guard lock(g_cache_mutex);
		if (auto it = g_cache.find(address); it != g_cache.end()) {
			return it->second;
		}
		generation = g_cache_generation;
	}

	std::string line = resolveLine(address);

	std::lock_guard lock(g_cache_mutex);
	if (generation == g_cache_generation) {
		g_cache.emplace(address, line);
	}
	return line;
}

/**
 * @brief Returns true for frames inside the logging machinery itself
 *
 * Matches `logging::...`, `Logger::...` and the C entry points (`toast_*`
 * with no `.` or `+`, so a module name like `toast_engine.dll+0x10` isn't
 * mistaken for one).
 *
 * @param line  A formatted frame
 * @return True if it should be skipped at the top of a trace
 */
static auto isLoggerFrame(std::string_view line) -> bool {
	const std::string_view function = line.substr(0, line.find(' '));
	if (function.starts_with("logging::") || function.starts_with("Logger::")) {
		return true;
	}
	return function.starts_with("toast_") && function.find_first_of(".+") == std::string_view::npos;
}

}

using namespace _detail;

CPPTRACE_FORCE_NO_INLINE
auto captureBacktrace(usize skip) noexcept -> RawBacktrace {
	RawBacktrace trace;
#ifdef _WIN32
	std::array<void*, RawBacktrace::k_capture_depth> addresses {};
	const USHORT count =
	    RtlCaptureStackBackTrace(static_cast<DWORD>(skip + 1), static_cast<DWORD>(addresses.size()), addresses.data(), nullptr);
	for (USHORT i = 0; i < count; ++i) {
		trace.frames[i] = reinterpret_cast<std::uintptr_t>(addresses[i]) - 1;
	}
	trace.count = static_cast<u8>(count);
#else
	trace.count = static_cast<u8>(cpptrace::safe_generate_raw_trace(trace.frames.data(), trace.frames.size(), skip + 1));
	if (trace.count == 0) {
		constexpr usize k_max_skip = 8;
		const usize skipped = std::min(skip, k_max_skip) + 1;    // + this function
		std::array<void*, k_max_skip + 1 + RawBacktrace::k_capture_depth> addresses {};
		const int captured = backtrace(addresses.data(), static_cast<int>(skipped + RawBacktrace::k_capture_depth));
		for (int i = static_cast<int>(skipped); i < captured; ++i) {
			// return addresses point past the call so subtract one
			trace.frames[trace.count++] = reinterpret_cast<std::uintptr_t>(addresses[static_cast<usize>(i)]) - 1;
		}
	}
#endif
	return trace;
}

auto formatBacktrace(const RawBacktrace& trace) -> std::string {
	std::string text;
	try {
		const usize count = std::min<usize>(trace.count, trace.frames.size());
		// skip logger frames only while they're at the top
		// a trace that passes through the logger deeper down stays intact
		usize kept = 0;
		bool leading = true;
		for (usize i = 0; i < count && kept < k_kept_frames; ++i) {
			const std::string line = cachedLine(trace.frames[i]);
			if (leading && isLoggerFrame(line)) {
				continue;
			}
			leading = false;
			if (kept > 0) {
				text += '\n';
			}
			text += line;
			++kept;
		}
	} catch (...) { (void)0; }    // keep whatever resolved
	return text;
}

void warmUpBacktrace() noexcept {
	try {
		const RawBacktrace trace = captureBacktrace();
		if (trace.count > 0) {
			[[maybe_unused]]
			auto line = cachedLine(trace.frames[0]);
		}
	} catch (...) { (void)0; }
}

void invalidateBacktraceCache() noexcept {
	const std::lock_guard symbols(g_symbol_mutex);
	const std::lock_guard lock(g_cache_mutex);
	g_cache.clear();
	++g_cache_generation;
#ifdef _WIN32
	g_symbol_loaded_modules.clear();
#ifndef TOAST_BACKTRACE_AVOID_DBGHELP
	unloadDbghelpSymbols();
#endif
#endif
}

}

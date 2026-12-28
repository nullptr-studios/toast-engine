/**
 * @file debug_layout.hpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief The memory toast-dap reads from a frozen process
 *
 * The engine and toast-dap both compile this file, but they may come from different builds: raise
 * DebugBlock::version when anything here changes
 *
 * @api TOAST_API
 * @ingroup api_scripting
 */

#pragma once

#include <string_view>
#include <toast/types.hpp>

namespace scripting::debug {

/// How the C++ function of a crossing can be found
enum class CrossingKind : u32 {
	method = 1,     ///< A reflected method, by name
	address = 2,    ///< A bound function, by address
	raw = 3         ///< A function that reads the Lua stack itself, only by stepping
};

/// One Lua frame under a crossing
struct DebugFrame {
	char source[160];     ///< Chunk name
	char function[64];    ///< Function name
	u32 line;             ///< Current line
	u32 pad;
};

/// One call from Lua into C++ that hasn't returned
struct DebugCrossing {
	u64 thread;               ///< OS thread id
	u32 active;               ///< 1 while it's running; everything else is only valid then
	u32 depth;                ///< 1 for the outermost crossing of the thread
	u32 kind;                 ///< A CrossingKind
	u32 frame_count;          ///< Used entries of frames
	u64 target;               ///< Address for CrossingKind::address
	char name[192];           ///< `Type::method` or `namespace.function`
	DebugFrame frames[32];    ///< Lua frames down to the previous crossing, innermost first
};

/**
 * @brief Hash of a script's text, to tell whether a packaged game runs the same one as the project
 * @param text  The script; line endings don't count
 * @return 64-bit FNV-1a hash
 */
constexpr auto textHash(std::string_view text) -> u64 {
	u64 hash = 14695981039346656037ULL;    // FNV-1a
	for (const char c : text) {
		if (c != '\r') {
			hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
		}
	}
	return hash;
}

/// One live node
struct DebugUid {
	u64 uid;           ///< Node UID
	u64 prefab;        ///< Asset UID of the prefab whose file declares it, 0 if it was made at runtime
	char path[240];    ///< Names from the root, `Court/Ball`
};

/// The block toast-dap reads
struct DebugBlock {
	u32 magic = 0x47424454;            ///< "TDBG"
	u32 version = 1;                   ///< Raised when the layout changes
	u32 crossing_count = 64;           ///< Size of crossings
	u32 uid_count = 0;                 ///< Size of uids
	const DebugUid* uids = nullptr;    ///< Sorted by uid
	u64 step_thread = 0;               ///< Thread step_request is for
	/// Written by toast-dap while the process is frozen:
	/// - 1 forget the thread's step and stop at the first Lua line after the call at step_depth ends
	/// - 2 only forget it
	volatile u32 step_request = 0;
	u32 step_depth = 0;                  ///< DebugCrossing::depth, for request 1
	u32 announced = 0;                   ///< Crossing that toast_debug_native_stop() was last called for
	u32 stop_count = 0;                  ///< Calls to toast_debug_native_stop()
	DebugCrossing crossings[64] = {};    ///< In no order
};

}

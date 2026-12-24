/**
 * @file scripting_params.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief The `scripting.*` settings: call depth limit and when Lua work fans out to worker threads
 * @ingroup api_scripting
 */

#pragma once

#include <cstdint>
#include <toast/export.hpp>
#include <toast/settings/group.hpp>
#include <toast/types.hpp>

/// Lua runtime internals: interpreters, script instances, proxies and the dispatch queue
namespace scripting {

// clang-format off
/**
 * @brief Settings group `scripting`, editable in project settings and from the console
 *
 * | Key | Default | Range | What it does |
 * |---|---|---|---|
 * | `scripting.calls.max_depth` | 48 | 8 to 256 | Nested script calls per thread before one is refused |
 * | `scripting.parallel.min_batch` | 8 | 1 to 1024 | Queued dispatch jobs needed before ScriptDispatch spreads them over workers |
 * | `scripting.parallel.min_lifecycle_scripts` | 16 | 1 to 4096 | Scripted nodes in one tree level needed before begin/end run in parallel |
 *
 * @see @ref manual_settings
 */
// clang-format on

struct ScriptingParams : toast::params::Group<"scripting"> {
	/// Shorthand for the parameter visibility enum
	using Kind = toast::params::Kind;

	/// `calls.max_depth`: how deep script-to-script calls may nest on one thread; a refused call logs "script calls are
	/// nested too deep" and is skipped, which turns an infinite call loop into an error line
	i32 max_call_depth = param(
	    &max_call_depth, "calls.max_depth", 48,
	    {.name = "Call depth", .min = 8, .max = 256, .description = "Nested script calls allowed before one is refused"}
	);
	/// `parallel.min_batch`: below this many queued cross-interpreter calls, ScriptDispatch::deliver() runs
	/// them on the calling thread instead of handing them to the thread pool
	i32 parallel_batch = param(
	    &parallel_batch, "parallel.min_batch", 8,
	    {.name = "Parallel batch",
			 .min = 1,
			 .max = 1024,
			 .kind = Kind::advanced,
			 .description = "Fewer script calls than this run on the calling thread"}
	);
	/// `parallel.min_lifecycle_scripts`: below this many scripted nodes in one tree level, the tick scheduler
	/// runs their begin/end/onEnable/onDisable callbacks on one thread
	i32 parallel_lifecycle = param(
	    &parallel_lifecycle, "parallel.min_lifecycle_scripts", 16,
	    {.name = "Parallel lifecycle",
			 .min = 1,
			 .max = 4096,
			 .kind = Kind::advanced,
			 .description = "Fewer scripts than this start and stop on one thread"}
	);
};

/**
 * @brief Returns the process-wide scripting settings
 * @return A function-local static, alive for the whole process
 * @threadsafe Reading the fields is fine from any thread; they're plain ints read without a lock.
 */
TOAST_API auto scriptingParams() -> ScriptingParams&;

}

/**
 * @file world_params.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief Settings of the `world` group
 * @ingroup api_ticking
 */

#pragma once

#include <cstdint>
#include <toast/export.hpp>
#include <toast/settings/group.hpp>
#include <toast/types.hpp>

namespace toast {

/**
 * @brief Tuning for runJobs(), the wave executor; all three are advanced settings and the defaults suit most machines
 *
 * | Key                                | Default | Range       | Effect                                                 |
 * |------------------------------------|---------|-------------|--------------------------------------------------------|
 * | `world.scheduler.queued_helpers`   | 4       | 1 to 64     | Helper jobs allowed in the pool queue per worker       |
 * | `world.scheduler.grace_idle`       | 2000 µs | 0 to 20000  | Wait for a helper to start while some workers are idle |
 * | `world.scheduler.grace_busy`       | 150 µs  | 0 to 20000  | Wait for a helper to start while all workers are busy  |
 *
 * @see @ref manual_settings, @ref manual_ticking
 */
struct WorldParams : params::Group<"world"> {
	/// Short name for params::Kind in the declarations below
	using Kind = params::Kind;

	/// Cap on queued, not yet started wave helpers, per worker thread, across all running waves
	i32 queued_helpers_per_worker = param(
	    &queued_helpers_per_worker, "scheduler.queued_helpers", 4,
	    {.name = "Helpers per worker",
			 .min = 1,
			 .max = 64,
			 .kind = Kind::advanced,
			 .description = "Jobs a wave queues for each worker thread"}
	);
	/// Microseconds a wave waits for a helper to start before running itself, when some workers are idle
	i32 grace_idle = param(
	    &grace_idle, "scheduler.grace_idle", 2000,
	    {.name = "Grace with idle workers",
			 .min = 0,
			 .max = 20000,
			 .unit = "µs",
			 .kind = Kind::advanced,
			 .description = "How long a wave waits for a helper while some are free"}
	);
	/// Microseconds a wave waits for a helper to start before running itself, when every worker is busy
	i32 grace_busy = param(
	    &grace_busy, "scheduler.grace_busy", 150,
	    {.name = "Grace with busy workers",
			 .min = 0,
			 .max = 20000,
			 .unit = "µs",
			 .kind = Kind::advanced,
			 .description = "How long a wave waits for a helper while all are busy"}
	);
};

/**
 * @brief Returns the live `world` settings
 * @return The process-wide instance, created on first use
 */
TOAST_API auto worldParams() -> WorldParams&;

}

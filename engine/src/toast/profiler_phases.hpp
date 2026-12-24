/**
 * @file profiler_phases.hpp
 * @author dario
 * @date 29 Oct 2026
 * @api TOAST_API
 * @brief Back-to-back Tracy zones for splitting one long function into named phases
 *
 * A function that runs several steps in a row can mark each with
 * TOAST_PHASE; every call closes the previous zone and opens the next one.
 *
 * @code
 * void Renderer::frame() {
 *     toast::PhaseZones phases;
 *     TOAST_PHASE(phases, "Cull");
 *     cull();
 *     TOAST_PHASE(phases, "Record");
 *     record();
 *     phases.end();
 *     present();    // not inside any phase
 * }
 * @endcode
 *
 * Without `TRACY_ENABLE` it all compiles to nothing
 *
 * @ingroup api_diagnostics
 */

#pragma once

#include <toast/types.hpp>
#include <tracy/Tracy.hpp>

#ifdef TRACY_ENABLE
#include <optional>

namespace toast {

/// Holds at most one open Tracy zone; see the file docs
class PhaseZones {
public:
	PhaseZones() = default;
	PhaseZones(const PhaseZones&) = delete;
	auto operator=(const PhaseZones&) -> PhaseZones& = delete;

	/**
	 * @brief Closes the current zone and opens one at @p location, use TOAST_PHASE instead of calling it
	 * @param location  Static source location with the phase label
	 */
	void next(const tracy::SourceLocationData* location) {
		m_zone.reset();
		m_zone.emplace(location);
	}

	/// Closes the current zone
	void end() { m_zone.reset(); }

private:
	std::optional<tracy::ScopedZone> m_zone;    ///< The open zone, if any
};

}

/// Ends the previous phase in @p phases and starts one called @p label (a string literal)
#define TOAST_PHASE(phases, label)                                    \
	do {                                                                \
		static constexpr tracy::SourceLocationData toast_phase_location { \
		  label, TracyFunction, TracyFile, static_cast<u32>(TracyLine), 0 \
		};                                                                \
		(phases).next(&toast_phase_location);                             \
	} while (false)

#else

namespace toast {

/// Holds at most one open Tracy zone
class PhaseZones {
public:
	/// Closes the current zone
	void end() { }
};

}

/// Ends the previous phase in @p phases and starts one called @p label, needs tracy
#define TOAST_PHASE(phases, label) static_cast<void>(phases)

#endif

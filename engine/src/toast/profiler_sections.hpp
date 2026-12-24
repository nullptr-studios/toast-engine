/**
 * @file profiler_sections.hpp
 * @author Xein
 * @date 16 Oct 2026
 * @brief Marks Tracy captures with what the engine was doing
 * @ingroup api_diagnostics
 */

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <toast/types.hpp>

namespace toast {

/**
 * @brief Keeps two nested Tracy sections open (mode, then world) and swaps them when either changes
 *
 * Call update() once a frame with the current state. Uses the custom
 * `TracySectionEnter`/`TracySectionLeave` API (new in Tracy 0.15), so the
 * capture's timeline shows "Play > Level1" bands.
 */
class ProfilerSections {
public:
	/// What the engine is running
	enum class Mode : u8 {
		none,        ///< No section
		editor,      ///< Editing, the world isn't ticking
		play,        ///< Play mode; a world section is opened too
		simulate,    ///< Simulate mode; a world section is opened too
	};

	ProfilerSections() = default;
	ProfilerSections(const ProfilerSections&) = delete;
	auto operator=(const ProfilerSections&) -> ProfilerSections& = delete;
	/// Leaves any open sections
	~ProfilerSections();

	/**
	 * @brief Brings the open sections in line with @p mode and @p world
	 * @param mode   Current mode
	 * @param world  World name; ignored unless the mode is play or simulate
	 */
	void update(Mode mode, std::string_view world);

private:
	Mode m_mode = Mode::none;    ///< Mode of the open section
	std::string m_world;         ///< World of the open section
	u32 m_mode_id = 0;           ///< Tracy section id for the mode, 0 when none is open
	u32 m_world_id = 0;          ///< Tracy section id for the world, 0 when none is open

	/// Leaves both sections, innermost first
	void leaveAll();
};
}

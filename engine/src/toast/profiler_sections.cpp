/**
 * @file profiler_sections.cpp
 * @ingroup api_diagnostics
 */

#include "profiler_sections.hpp"

namespace toast {

namespace _detail {
/**
 * @brief Section name for a mode
 * @param mode  The mode
 * @return `"Editor"`, `"Play"`, `"Simulate"`, or `""` for none
 */
[[maybe_unused]]
static auto label(ProfilerSections::Mode mode) -> const char* {
	switch (mode) {
		case ProfilerSections::Mode::editor: return "Editor";
		case ProfilerSections::Mode::play: return "Play";
		case ProfilerSections::Mode::simulate: return "Simulate";
		case ProfilerSections::Mode::none: break;
	}
	return "";
}

/**
 * @brief Whether a mode gets a nested world section
 * @param mode  The mode
 * @return True for play and simulate
 */
static auto hasWorld(ProfilerSections::Mode mode) -> bool {
	return mode == ProfilerSections::Mode::play || mode == ProfilerSections::Mode::simulate;
}
}

using namespace _detail;

ProfilerSections::~ProfilerSections() {
	leaveAll();
}

void ProfilerSections::leaveAll() {
	TracySectionLeave(m_world_id);
	TracySectionLeave(m_mode_id);
	m_world_id = 0;
	m_mode_id = 0;
}

void ProfilerSections::update(Mode mode, std::string_view world) {
	if (!hasWorld(mode)) {
		world = {};
	}

	// Section ids belong to a Tracy connection
	// When nobody's connected the old ids are meaningless, so we forget them and reopen
	// both sections on the next frame a profiler is attached
	const bool connected = TracyIsConnected;
	if (!connected) {
		m_world_id = 0;
		m_mode_id = 0;
	}

	// Sections nest
	// A mode change closes both, while a world change only closes the inner one
	// Then reopen whatever is missing
	if (mode != m_mode) {
		leaveAll();
	} else if (world != m_world) {
		TracySectionLeave(m_world_id);
		m_world_id = 0;
	}
	m_mode = mode;
	m_world = world;

	if (!connected || m_mode == Mode::none) {
		return;
	}

	if (m_mode_id == 0) {
		m_mode_id = TracySectionEnter("%s", label(m_mode));
	}
	if (hasWorld(m_mode) && m_world_id == 0) {
		m_world_id = TracySectionEnter("%s", m_world.c_str());
	}
}
}

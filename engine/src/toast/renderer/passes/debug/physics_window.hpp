/// @file physics_window.hpp
/// @date 03 Dec 2026

#pragma once

#if defined(TOAST_DEV_TOOLS)

#include <cstdint>
#include <string>
#include <toast/physics/simulator.hpp>
#include <vector>

namespace renderer {

/// Islands, contacts, sleep and tick history of the simulator, shown while physics.debug.window is on
class PhysicsWindow {
public:
	/// Render thread only
	void draw();

private:
	struct RecordedTick {
		uint64_t tick = 0;
		physics::DebugTickSample sample;
	};

	void drawSummary(const physics::Simulator::PhysicsStepProfile& phys);
	void drawPhasesTab(const physics::Simulator::PhysicsStepProfile& phys) const;
	void drawIslandsTab() const;
	void drawContactsTab(const physics::Simulator::PhysicsStepProfile& phys) const;
	void drawSleepTab(const physics::Simulator::PhysicsStepProfile& phys);
	static void drawDestructionTab(const physics::Simulator::PhysicsStepProfile& phys);
	static void drawColorsTab();

	/// Appends the ticks the snapshot has that the recording does not
	void record();
	/// Writes ticks, islands, manifolds and awake bodies to cache://exports/
	void exportCsv();

	physics::PhysicsDebugSnapshot m_snapshot;

	bool m_recording = false;
	uint64_t m_recorded_until = 0;
	std::vector<RecordedTick> m_recorded;

	std::string m_export_status;
	bool m_export_failed = false;
};

}

#endif

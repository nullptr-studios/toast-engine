/// @file physics_window.cpp
/// @date 03 Dec 2026

#include "toast/renderer/passes/debug/physics_window.hpp"

#if defined(TOAST_DEV_TOOLS)

#include <algorithm>
#include <array>
#include <bit>
#include <cfloat>
#include <chrono>
#include <cstdint>
#include <format>
#include <imgui.h>
#include <numeric>
#include <span>
#include <string>
#include <toast/assets/asset_manager.hpp>
#include <toast/params/registry.hpp>
#include <toast/physics/debug_visuals.hpp>
#include <toast/physics/physics_settings.hpp>
#include <vector>

namespace renderer {
namespace {

// Prefixed like perf_window.cpp since unity builds merge the debug passes

using physics::AwakeReason;
using physics::DebugPhase;
using physics::NarrowPhasePairType;
using Profile = physics::Simulator::PhysicsStepProfile;

const ImVec4 k_phys_good(0.45f, 0.85f, 0.45f, 1.0f);
const ImVec4 k_phys_warn(1.0f, 0.72f, 0.25f, 1.0f);
const ImVec4 k_phys_bad(1.0f, 0.38f, 0.38f, 1.0f);
constexpr ImU32 k_phys_graph_bg = IM_COL32(0, 0, 0, 90);
constexpr ImU32 k_phys_budget_line = IM_COL32(255, 255, 255, 110);
constexpr ImU32 k_phys_spike = IM_COL32(255, 60, 60, 255);
constexpr ImU32 k_phys_deep_row = IM_COL32(140, 80, 0, 110);
constexpr ImGuiTableFlags k_phys_list_flags = ImGuiTableFlags_Sortable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg |
                                              ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit |
                                              ImGuiTableFlags_Resizable;

constexpr size_t k_phys_phase_count = static_cast<size_t>(DebugPhase::count);
constexpr std::array<const char*, k_phys_phase_count> k_phys_phase_names {
  "Damage", "Connectivity", "Narrow phase", "Contact cache", "Wake", "Prepare", "Build islands", "Solve", "Sleep", "Other"
};
constexpr std::array<ImU32, k_phys_phase_count> k_phys_phase_colors {
  IM_COL32(230, 90, 90, 255),
  IM_COL32(230, 150, 70, 255),
  IM_COL32(230, 210, 80, 255),
  IM_COL32(150, 210, 90, 255),
  IM_COL32(80, 200, 140, 255),
  IM_COL32(80, 190, 220, 255),
  IM_COL32(90, 130, 230, 255),
  IM_COL32(150, 100, 230, 255),
  IM_COL32(210, 100, 200, 255),
  IM_COL32(140, 140, 140, 255)
};
constexpr std::array<const char*, static_cast<size_t>(NarrowPhasePairType::count) + 1> k_phys_pair_names {
  "sphere-sphere",
  "sphere-box",
  "sphere-capsule",
  "box-box",
  "box-capsule",
  "capsule-capsule",
  "sphere-voxel",
  "box-voxel",
  "capsule-voxel",
  "voxel-voxel",
  "?"
};

struct PhysReason {
	const char* name;
	const char* meaning;
	ImU32 color;
};

constexpr std::array<PhysReason, static_cast<size_t>(AwakeReason::count)> k_phys_reasons {
  {
   {"Sleep off", "allow_sleep is off on the body", IM_COL32(150, 150, 150, 255)},
   {"Moving", "Faster than the sleep threshold", IM_COL32(230, 90, 90, 255)},
   {"No support", "Nothing underneath, so falling", IM_COL32(230, 160, 60, 255)},
   {"Moving neighbor", "Still, but touching a body that moves", IM_COL32(220, 200, 80, 255)},
   {"Settling", "Still, sleep timer not full yet", IM_COL32(90, 180, 230, 255)},
   {"Joint group", "Ready, a jointed partner is not", IM_COL32(170, 120, 230, 255)},
   }
};

enum class PhysLevel : uint8_t {
	good,
	warn,
	bad
};

auto physLevel(bool bad, bool warn) -> PhysLevel {
	if (bad) {
		return PhysLevel::bad;
	}
	return warn ? PhysLevel::warn : PhysLevel::good;
}

auto physLevelColor(PhysLevel level) -> ImVec4 {
	switch (level) {
		case PhysLevel::bad: return k_phys_bad;
		case PhysLevel::warn: return k_phys_warn;
		case PhysLevel::good: break;
	}
	return k_phys_good;
}

auto physColor(const glm::vec4& color) -> ImU32 {
	return ImGui::ColorConvertFloat4ToU32(ImVec4(color.r, color.g, color.b, 1.0f));
}

auto physPairName(NarrowPhasePairType type) -> const char* {
	return k_phys_pair_names[std::min(static_cast<size_t>(type), k_phys_pair_names.size() - 1)];
}

auto physPhaseTotal(const physics::DebugTickSample& sample) -> float {
	return std::accumulate(sample.phase_ms.begin(), sample.phase_ms.end(), 0.0f);
}

auto physPercentile(std::vector<float> values, float fraction) -> float {
	if (values.empty()) {
		return 0.0f;
	}
	const auto nth = static_cast<size_t>(fraction * static_cast<float>(values.size() - 1));
	std::ranges::nth_element(values, values.begin() + static_cast<ptrdiff_t>(nth));
	return values[nth];
}

void physSwatch(ImU32 color) {
	const float size = ImGui::GetTextLineHeight() * 0.7f;
	const ImVec2 cursor = ImGui::GetCursorScreenPos();
	const float pad = (ImGui::GetTextLineHeight() - size) * 0.5f;
	ImGui::GetWindowDrawList()->AddRectFilled(
	    ImVec2(cursor.x, cursor.y + pad), ImVec2(cursor.x + size, cursor.y + pad + size), color, 2.0f
	);
	ImGui::Dummy(ImVec2(size, ImGui::GetTextLineHeight()));
	ImGui::SameLine();
}

void physShare(float fraction) {
	const float clamped = std::clamp(fraction, 0.0f, 1.0f);
	const std::string label = std::format("{:.0f}%", clamped * 100.0f);
	ImGui::ProgressBar(clamped, ImVec2(ImGui::GetFontSize() * 8.0f, 0.0f), label.c_str());
}

void physVerdict(const char* heading, PhysLevel level, const char* label, const std::string& detail) {
	ImGui::TextDisabled("%s", heading);
	ImGui::SameLine();
	ImGui::TextColored(physLevelColor(level), "%-5s", label);
	if (!detail.empty()) {
		ImGui::SameLine();
		ImGui::TextDisabled("%s", detail.c_str());
	}
}

/// Label and value rows in the perf window's style, call between BeginTable(id, 2) and EndTable
void physRow(const char* label, const std::string& value) {
	ImGui::TableNextRow();
	ImGui::TableNextColumn();
	ImGui::TextDisabled("%s", label);
	ImGui::TableNextColumn();
	ImGui::TextUnformatted(value.c_str());
}

void physRowColored(const char* label, const ImVec4& color, const std::string& value) {
	ImGui::TableNextRow();
	ImGui::TableNextColumn();
	ImGui::TextDisabled("%s", label);
	ImGui::TableNextColumn();
	ImGui::TextColored(color, "%s", value.c_str());
}

auto physBeginRows(const char* id) -> bool {
	return ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit);
}

/// Sort order of @p count rows by the table's first sort spec, @p key gives a row's value in a column
template<typename Key>
void physSortRows(std::vector<size_t>& order, size_t count, Key key) {
	order.resize(count);
	std::iota(order.begin(), order.end(), size_t {0});
	const ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs();
	if (specs == nullptr || specs->SpecsCount == 0) {
		return;
	}
	const int column = specs->Specs[0].ColumnIndex;
	const bool ascending = specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending;
	std::ranges::stable_sort(order, [&](size_t lhs, size_t rhs) {
		const double a = key(lhs, column);
		const double b = key(rhs, column);
		return ascending ? a < b : a > b;
	});
}

/// Stacked ms per phase, newest on the right, the step budget as a line and a red tick over spikes
void physPhaseGraph(std::span<const physics::DebugTickSample> history, float budget_ms) {
	const float width = std::max(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 20.0f);
	const float height = ImGui::GetFontSize() * 4.0f;
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	ImGui::InvisibleButton("##phys_graph", ImVec2(width, height));
	ImDrawList* draw = ImGui::GetWindowDrawList();
	draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), k_phys_graph_bg, 2.0f);
	if (history.empty()) {
		return;
	}

	std::vector<float> totals(history.size());
	for (size_t i = 0; i < history.size(); ++i) {
		totals[i] = physPhaseTotal(history[i]);
	}
	const float median = physPercentile(totals, 0.5f);
	const float scale = std::max(*std::ranges::max_element(totals), 0.01f);

	const float column = width / static_cast<float>(physics::k_debug_history);
	const float first = origin.x + width - (column * static_cast<float>(history.size()));
	for (size_t i = 0; i < history.size(); ++i) {
		const float left = first + (column * static_cast<float>(i));
		const float right = left + std::max(column, 1.0f);
		float bottom = origin.y + height;
		for (size_t p = 0; p < k_phys_phase_count; ++p) {
			const float bar = history[i].phase_ms[p] / scale * height;
			if (bar > 0.0f) {
				draw->AddRectFilled(ImVec2(left, bottom - bar), ImVec2(right, bottom), k_phys_phase_colors[p]);
				bottom -= bar;
			}
		}
		if (median > 0.0f && totals[i] > 2.0f * median) {
			draw->AddRectFilled(ImVec2(left, origin.y), ImVec2(right, origin.y + 3.0f), k_phys_spike);
		}
	}
	if (budget_ms <= scale) {
		const float y = origin.y + height - (budget_ms / scale * height);
		draw->AddLine(ImVec2(origin.x, y), ImVec2(origin.x + width, y), k_phys_budget_line);
	}
	const std::string scale_label = std::format("{:.1f} ms", scale);
	draw->AddText(ImVec2(origin.x + 4.0f, origin.y + 1.0f), IM_COL32(255, 255, 255, 90), scale_label.c_str());

	if (ImGui::IsItemHovered()) {
		const float mouse = ImGui::GetIO().MousePos.x;
		if (mouse >= first) {
			const size_t i = std::min(static_cast<size_t>((mouse - first) / column), history.size() - 1);
			ImGui::BeginTooltip();
			ImGui::Text("%.2f ms, %zu ticks ago", totals[i], history.size() - 1 - i);
			for (size_t p = 0; p < k_phys_phase_count; ++p) {
				physSwatch(k_phys_phase_colors[p]);
				ImGui::Text("%-14s %5.2f", k_phys_phase_names[p], history[i].phase_ms[p]);
			}
			ImGui::EndTooltip();
		}
	}
}

auto physCsvBytes(const std::string& text) -> std::vector<uint8_t> {
	return {text.begin(), text.end()};
}

}

void PhysicsWindow::draw() {
	const ImGuiIO& io = ImGui::GetIO();
	const float font = ImGui::GetFontSize();
	ImGui::SetNextWindowPos(ImVec2(12.0f, 12.0f), ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowSize(ImVec2(font * 40.0f, font * 36.0f), ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowSizeConstraints(ImVec2(font * 24.0f, font * 12.0f), ImVec2(io.DisplaySize.x, io.DisplaySize.y));
	ImGui::SetNextWindowBgAlpha(0.88f);

	bool open = true;
	const bool visible = ImGui::Begin("Physics", &open, ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
	if (!open) {
		toast::params::Registry::get().request("physics.debug.window", false);
		physics::Simulator::setDebugSelectedIsland(std::nullopt);
		physics::Simulator::setDebugSelectedBody(std::nullopt);
	}
	if (!visible) {
		ImGui::End();
		return;
	}
	if (!physics::Simulator::copyDebugSnapshot(m_snapshot)) {
		ImGui::TextDisabled("Waiting for a physics tick");
		ImGui::End();
		return;
	}
	if (m_recording) {
		record();
	}

	const Profile& phys = physics::Simulator::stepProfile();
	drawSummary(phys);

	if (ImGui::BeginTabBar("##phys_tabs")) {
		if (ImGui::BeginTabItem("Phases")) {
			drawPhasesTab(phys);
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem("Islands")) {
			drawIslandsTab();
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem("Contacts")) {
			drawContactsTab(phys);
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem("Sleep")) {
			drawSleepTab(phys);
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem("Destruction")) {
			drawDestructionTab(phys);
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem("Colors")) {
			drawColorsTab();
			ImGui::EndTabItem();
		}
		ImGui::EndTabBar();
	}
	ImGui::End();
}

void PhysicsWindow::drawSummary(const Profile& phys) {
	const std::vector<physics::DebugTickSample>& history = m_snapshot.history;
	const auto budget_ms = static_cast<float>(physics::tunables().fixedDelta() * 1000.0);
	std::vector<float> ticks(history.size());
	std::ranges::transform(history, ticks.begin(), [](const physics::DebugTickSample& s) { return s.tick_ms; });

	const auto tick_ms = static_cast<float>(phys.tick_ms);
	ImGui::TextColored(physLevelColor(physLevel(tick_ms > budget_ms, tick_ms > budget_ms * 0.5f)), "%6.2f ms", tick_ms);
	ImGui::SameLine();
	ImGui::TextDisabled(
	    "p99 %.1f  max %.1f   step %.1f ms",
	    physPercentile(ticks, 0.99f),
	    ticks.empty() ? 0.0f : *std::ranges::max_element(ticks),
	    budget_ms
	);
	if (phys.ticks_this_frame > 1) {
		ImGui::SameLine();
		ImGui::TextColored(
		    k_phys_warn, "%zu ticks this frame%s", phys.ticks_this_frame, phys.ticks_capped_by_time_budget ? ", capped" : ""
		);
	}
	ImGui::TextDisabled(
	    "%zu dynamic  %zu awake   %zu islands   %zu manifolds  %zu constraints",
	    phys.dynamic_body_count,
	    phys.awake_body_count,
	    m_snapshot.islands.size(),
	    phys.manifold_count,
	    phys.constraints
	);

	physPhaseGraph(history, budget_ms);

	const std::string solver_detail =
	    std::format("{} rounds deepest, {} constraints", phys.max_constraint_batches, phys.constraints);
	physVerdict(
	    "Solver",
	    physLevel(phys.max_constraint_batches > 32, phys.max_constraint_batches > 16),
	    phys.max_constraint_batches > 16 ? "deep" : "ok",
	    solver_detail
	);

	const auto reasons = m_snapshot.awake_reasons;
	const auto top = static_cast<size_t>(std::ranges::max_element(reasons) - reasons.begin());
	const bool restless = phys.dynamic_body_count >= 10 && phys.awake_body_count * 2 > phys.dynamic_body_count;
	physVerdict(
	    "Sleep ",
	    physLevel(false, restless),
	    restless ? "busy" : "ok",
	    phys.awake_body_count > 0
	        ? std::format("{} of {} awake, mostly {}", phys.awake_body_count, phys.dynamic_body_count, k_phys_reasons[top].name)
					: std::format("all {} asleep", phys.dynamic_body_count)
	);

	const float pool = phys.brick_pool_capacity > 0
	                       ? static_cast<float>(phys.brick_pool_allocated) / static_cast<float>(phys.brick_pool_capacity)
	                       : 0.0f;
	const bool failed = phys.fragment_spawn_failures > 0;
	const bool backlog = phys.connectivity_shapes_waiting > 0;
	const char* backlog_word = backlog ? "behind" : "ok";
	physVerdict(
	    "Bricks",
	    physLevel(failed || pool > 0.9f, backlog || pool > 0.75f),
	    failed ? "full" : backlog_word,
	    std::format(
	        "pool {:.0f}%{}",
	        pool * 100.0f,
	        backlog ? std::format(", {} shapes wait on connectivity", phys.connectivity_shapes_waiting) : ""
	    )
	);

	if (ImGui::SmallButton(m_recording ? "Stop recording" : "Record")) {
		m_recording = !m_recording;
		if (m_recording) {
			m_recorded.clear();
			m_recorded_until = 0;
		}
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Keep every tick until stopped, the graph only holds the last %zu", physics::k_debug_history);
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("Export CSV")) {
		exportCsv();
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Ticks (the recording, or the last %zu), islands, manifolds and awake bodies", physics::k_debug_history);
	}
	ImGui::SameLine();
	if (m_recording) {
		ImGui::TextColored(k_phys_bad, "recording %zu ticks", m_recorded.size());
	} else if (!m_export_status.empty()) {
		ImGui::TextColored(m_export_failed ? k_phys_bad : k_phys_good, "%s", m_export_status.c_str());
	} else if (!m_recorded.empty()) {
		ImGui::TextDisabled("%zu ticks recorded", m_recorded.size());
	}
}

void PhysicsWindow::drawPhasesTab(const Profile& phys) const {
	const std::vector<physics::DebugTickSample>& history = m_snapshot.history;
	std::array<float, k_phys_phase_count> average {};
	for (const physics::DebugTickSample& sample : history) {
		for (size_t p = 0; p < k_phys_phase_count; ++p) {
			average[p] += sample.phase_ms[p];
		}
	}
	const float count = std::max(static_cast<float>(history.size()), 1.0f);
	const float total = std::accumulate(average.begin(), average.end(), 0.0f) / count;

	ImGui::SeparatorText(std::format("Per tick, average of {}", history.size()).c_str());
	if (ImGui::BeginTable("##phys_phases", 4, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
		ImGui::TableSetupColumn("Phase");
		ImGui::TableSetupColumn("Last");
		ImGui::TableSetupColumn("Avg");
		ImGui::TableSetupColumn("Share");
		ImGui::TableHeadersRow();
		for (size_t p = 0; p < k_phys_phase_count; ++p) {
			const float avg = average[p] / count;
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			physSwatch(k_phys_phase_colors[p]);
			ImGui::TextUnformatted(k_phys_phase_names[p]);
			ImGui::TableNextColumn();
			ImGui::Text("%6.2f ms", history.empty() ? 0.0f : history.back().phase_ms[p]);
			ImGui::TableNextColumn();
			ImGui::Text("%6.2f ms", avg);
			ImGui::TableNextColumn();
			physShare(total > 0.0f ? avg / total : 0.0f);
		}
		ImGui::EndTable();
	}

	ImGui::SeparatorText("Last tick");
	if (physBeginRows("##phys_counts")) {
		physRow("Character calls", std::format("{} sweeps  {} overlaps", phys.character_sweep_calls, phys.character_overlap_calls));
		physRow("Constraints", std::format("{} rejected  {} invalid", phys.rejected_constraints, phys.invalid_constraints));
		physRow("Position fixes", std::format("{}", phys.position_corrections));
		physRow("Joints", std::format("{}  {} broke", phys.joint_count, phys.joints_broken));
		physRow("Tunneling capped", std::format("{} bodies", phys.tunneling_limited));
		ImGui::EndTable();
	}
}

void PhysicsWindow::drawIslandsTab() const {
	const std::vector<physics::DebugIslandRow>& islands = m_snapshot.islands;
	if (islands.empty()) {
		ImGui::TextDisabled("No islands this tick");
		return;
	}

	constexpr size_t k_buckets = 7;
	std::array<float, k_buckets> buckets {};
	size_t contact_islands = 0;
	size_t deepest = islands.size();
	for (size_t i = 0; i < islands.size(); ++i) {
		const physics::DebugIslandRow& row = islands[i];
		const auto bucket = static_cast<size_t>(std::bit_width(std::max(row.bodies, 1u))) - 1;
		buckets[std::min(bucket, k_buckets - 1)] += 1.0f;
		contact_islands += row.jointed ? 0 : 1;
		if (row.sets_wave_count && deepest == islands.size()) {
			deepest = i;
		}
	}

	if (physBeginRows("##phys_island_summary")) {
		physRow("Islands", std::format("{} contact  {} jointed", contact_islands, islands.size() - contact_islands));
		if (deepest < islands.size()) {
			physRowColored(
			    "Deepest",
			    k_phys_warn,
			    std::format("#{}, {} rounds, every contact island waits for it", deepest, islands[deepest].batches)
			);
		}
		physRow(
		    "Bodies each",
		    std::format(
		        "1: {:.0f}  2-3: {:.0f}  4-7: {:.0f}  8-15: {:.0f}  16-31: {:.0f}  32-63: {:.0f}  64+: {:.0f}",
		        buckets[0],
		        buckets[1],
		        buckets[2],
		        buckets[3],
		        buckets[4],
		        buckets[5],
		        buckets[6]
		    )
		);
		ImGui::EndTable();
	}
	ImGui::PlotHistogram(
	    "##phys_island_sizes",
	    buckets.data(),
	    static_cast<int>(k_buckets),
	    0,
	    nullptr,
	    0.0f,
	    FLT_MAX,
	    ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 3.0f)
	);

	const std::optional<physics::BodyID> selected = physics::Simulator::debugSelectedIsland();
	if (selected) {
		if (ImGui::SmallButton("Clear selection")) {
			physics::Simulator::setDebugSelectedIsland(std::nullopt);
		}
	} else {
		ImGui::TextDisabled("Click a row to highlight the island in the world");
	}

	if (!ImGui::BeginTable("##phys_islands", 11, k_phys_list_flags)) {
		return;
	}
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("#");
	ImGui::TableSetupColumn("Bodies", ImGuiTableColumnFlags_PreferSortDescending);
	ImGui::TableSetupColumn("Constraints", ImGuiTableColumnFlags_PreferSortDescending);
	ImGui::TableSetupColumn("Manifolds", ImGuiTableColumnFlags_PreferSortDescending);
	ImGui::TableSetupColumn("Joints", ImGuiTableColumnFlags_PreferSortDescending);
	ImGui::TableSetupColumn("Rounds", ImGuiTableColumnFlags_PreferSortDescending);
	ImGui::TableSetupColumn("Widest", ImGuiTableColumnFlags_PreferSortDescending);
	ImGui::TableSetupColumn("Cost", ImGuiTableColumnFlags_PreferSortDescending | ImGuiTableColumnFlags_DefaultSort);
	ImGui::TableSetupColumn("Max pen", ImGuiTableColumnFlags_PreferSortDescending);
	ImGui::TableSetupColumn("Impulse", ImGuiTableColumnFlags_PreferSortDescending);
	ImGui::TableSetupColumn("Joint ms", ImGuiTableColumnFlags_PreferSortDescending);
	ImGui::TableHeadersRow();

	const uint32_t iterations = physics::tunables().solver_iterations;
	// Contact islands share lockstep waves, so cost is work done, not time
	const auto cost = [iterations](const physics::DebugIslandRow& row) {
		return static_cast<double>(row.constraints) * iterations;
	};
	static std::vector<size_t> order;
	physSortRows(order, islands.size(), [&](size_t i, int column) -> double {
		const physics::DebugIslandRow& row = islands[i];
		switch (column) {
			case 1: return row.bodies;
			case 2: return row.constraints;
			case 3: return row.manifolds;
			case 4: return row.joints;
			case 5: return row.batches;
			case 6: return row.widest_batch;
			case 7: return cost(row);
			case 8: return row.max_penetration;
			case 9: return row.normal_impulse;
			case 10: return row.jointed_ms;
			default: return static_cast<double>(i);
		}
	});

	ImGuiListClipper clipper;
	clipper.Begin(static_cast<int>(order.size()));
	while (clipper.Step()) {
		for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
			const size_t i = order[static_cast<size_t>(r)];
			const physics::DebugIslandRow& row = islands[i];
			ImGui::TableNextRow();
			if (row.sets_wave_count) {
				ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, k_phys_deep_row);
			}
			ImGui::TableNextColumn();
			ImGui::PushID(static_cast<int>(i));
			const bool is_selected = selected && row.sort_key == *selected;
			physSwatch(physColor(physics::debugIslandColor(static_cast<uint32_t>(i))));
			if (ImGui::Selectable(
			        std::to_string(i).c_str(), is_selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap
			    )) {
				physics::Simulator::setDebugSelectedIsland(is_selected ? std::nullopt : std::optional {row.sort_key});
			}
			ImGui::PopID();
			ImGui::TableNextColumn();
			ImGui::Text("%u", row.bodies);
			ImGui::TableNextColumn();
			ImGui::Text("%u", row.constraints);
			ImGui::TableNextColumn();
			ImGui::Text("%u", row.manifolds);
			ImGui::TableNextColumn();
			ImGui::Text("%u", row.joints);
			ImGui::TableNextColumn();
			ImGui::Text("%u", row.batches);
			ImGui::TableNextColumn();
			ImGui::Text("%u", row.widest_batch);
			ImGui::TableNextColumn();
			ImGui::Text("%.0f", cost(row));
			ImGui::TableNextColumn();
			ImGui::Text("%.3f", row.max_penetration);
			ImGui::TableNextColumn();
			ImGui::Text("%.2f", row.normal_impulse);
			ImGui::TableNextColumn();
			if (row.jointed) {
				ImGui::Text("%.3f", row.jointed_ms);
			}
		}
	}
	ImGui::EndTable();
}

void PhysicsWindow::drawContactsTab(const Profile& phys) const {
	const bool timed = physics::tunables().time_narrow_pairs;
	ImGui::SeparatorText("Narrow phase");
	if (physBeginRows("##phys_narrow")) {
		physRow(
		    "Candidates", std::format("{} in {} jobs, {} collided", phys.narrow_candidates, phys.narrow_jobs, phys.narrow_collisions)
		);
		physRow(
		    "Skipped", std::format("{} sleeping pairs  {} rejected manifolds", phys.sleeping_pairs_skipped, phys.rejected_manifolds)
		);
		ImGui::EndTable();
	}

	double pair_total = 0.0;
	for (const double ms : phys.narrow_pair_time_ms) {
		pair_total += ms;
	}
	if (ImGui::BeginTable("##phys_pairs", 4, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
		ImGui::TableSetupColumn("Pair");
		ImGui::TableSetupColumn("Candidates");
		ImGui::TableSetupColumn("Time");
		ImGui::TableSetupColumn("Share");
		ImGui::TableHeadersRow();
		for (size_t t = 0; t < static_cast<size_t>(NarrowPhasePairType::count); ++t) {
			if (phys.narrow_pair_candidates[t] == 0) {
				continue;
			}
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(k_phys_pair_names[t]);
			ImGui::TableNextColumn();
			ImGui::Text("%zu", phys.narrow_pair_candidates[t]);
			ImGui::TableNextColumn();
			if (timed) {
				ImGui::Text("%6.2f ms", phys.narrow_pair_time_ms[t]);
				ImGui::TableNextColumn();
				physShare(pair_total > 0.0 ? static_cast<float>(phys.narrow_pair_time_ms[t] / pair_total) : 0.0f);
			} else {
				ImGui::TextDisabled("-");
				ImGui::TableNextColumn();
			}
		}
		ImGui::EndTable();
	}
	if (!timed) {
		ImGui::TextDisabled("Turn on Time narrow phase pairs in the physics settings for times");
	}

	ImGui::SeparatorText("Voxel pairs");
	if (physBeginRows("##phys_voxel_pairs")) {
		const auto candidates = [&phys](NarrowPhasePairType type) { return phys.narrow_pair_candidates[static_cast<size_t>(type)]; };
		physRow(
		    "Split",
		    std::format(
		        "box-voxel {} of {}  voxel-voxel {} of {}",
		        phys.box_voxel_split_pairs,
		        candidates(NarrowPhasePairType::box_voxel),
		        phys.voxel_voxel_split_pairs,
		        candidates(NarrowPhasePairType::voxel_voxel)
		    )
		);
		physRow(
		    "Largest",
		    std::format(
		        "box-voxel {} voxels ({:.2f} m)  voxel-voxel {} voxels",
		        phys.box_voxel_max_estimated_voxels,
		        phys.box_voxel_max_extent_meters,
		        phys.voxel_voxel_max_estimated_voxels
		    )
		);
		physRow(
		    "Voxel-voxel overlap",
		    std::format("{} of {} resolved pairs", phys.voxel_voxel_nondegenerate_pairs, phys.voxel_voxel_resolved_pairs)
		);
		physRow(
		    "Split thresholds",
		    std::format(
		        "box-voxel {}  voxel-voxel {}  {} regions",
		        physics::tunables().box_voxel_split_min_voxels,
		        physics::tunables().voxel_voxel_split_min_voxels,
		        physics::tunables().voxel_pair_split_regions
		    )
		);
		ImGui::EndTable();
	}

	ImGui::SeparatorText("Contact cache");
	const size_t cached = phys.reused_cached_contacts + phys.cold_cached_contacts;
	if (physBeginRows("##phys_cache")) {
		physRow(
		    "Reused",
		    std::format(
		        "{:.0f}%  ({} of {})",
		        cached > 0 ? 100.0 * static_cast<double>(phys.reused_cached_contacts) / static_cast<double>(cached) : 100.0,
		        phys.reused_cached_contacts,
		        cached
		    )
		);
		physRow("Resting pairs kept", std::format("{}", phys.reused_contact_pairs));
		physRow("Warm started", std::format("{} constraints", phys.warm_started_constraints));
		physRow(
		    "Contacts",
		    std::format(
		        "{} begin  {} persist  {} end  {} points",
		        phys.contact_begins,
		        phys.contact_persists,
		        phys.contact_ends,
		        phys.contact_points
		    )
		);
		ImGui::EndTable();
	}

	const std::vector<physics::DebugManifoldRow>& manifolds = m_snapshot.manifolds;
	ImGui::SeparatorText("Manifolds");
	if (m_snapshot.manifolds_truncated) {
		ImGui::TextColored(k_phys_warn, "First %zu of %zu", manifolds.size(), phys.manifold_count);
	}
	if (manifolds.empty() || !ImGui::BeginTable("##phys_manifolds", 7, k_phys_list_flags)) {
		return;
	}
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("Shape A");
	ImGui::TableSetupColumn("Shape B");
	ImGui::TableSetupColumn("Pair");
	ImGui::TableSetupColumn("Points", ImGuiTableColumnFlags_PreferSortDescending);
	ImGui::TableSetupColumn("Max pen", ImGuiTableColumnFlags_PreferSortDescending);
	ImGui::TableSetupColumn("Impulse", ImGuiTableColumnFlags_PreferSortDescending | ImGuiTableColumnFlags_DefaultSort);
	ImGui::TableSetupColumn("Island");
	ImGui::TableHeadersRow();

	static std::vector<size_t> order;
	physSortRows(order, manifolds.size(), [&](size_t i, int column) -> double {
		const physics::DebugManifoldRow& row = manifolds[i];
		switch (column) {
			case 0: return row.pair.a.shape.slot;
			case 1: return row.pair.b.shape.slot;
			case 2: return static_cast<double>(row.type);
			case 3: return row.contacts;
			case 4: return row.max_penetration;
			case 5: return row.normal_impulse;
			case 6: return row.island;
			default: return static_cast<double>(i);
		}
	});

	ImGuiListClipper clipper;
	clipper.Begin(static_cast<int>(order.size()));
	while (clipper.Step()) {
		for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
			const physics::DebugManifoldRow& row = manifolds[order[static_cast<size_t>(r)]];
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::Text("%u", row.pair.a.shape.slot);
			ImGui::TableNextColumn();
			ImGui::Text("%u", row.pair.b.shape.slot);
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(physPairName(row.type));
			ImGui::TableNextColumn();
			ImGui::Text("%u", static_cast<unsigned>(row.contacts));
			ImGui::TableNextColumn();
			ImGui::Text("%.3f", row.max_penetration);
			ImGui::TableNextColumn();
			ImGui::Text("%.2f", row.normal_impulse);
			ImGui::TableNextColumn();
			if (row.island == physics::k_debug_no_island) {
				ImGui::TextDisabled("-");
			} else {
				ImGui::Text("%u", row.island);
			}
		}
	}
	ImGui::EndTable();
}

void PhysicsWindow::drawSleepTab(const Profile& phys) {
	const std::vector<physics::DebugTickSample>& history = m_snapshot.history;
	const float width = std::max(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 20.0f);

	const float awake_share = phys.dynamic_body_count > 0
	                              ? static_cast<float>(phys.awake_body_count) / static_cast<float>(phys.dynamic_body_count)
	                              : 0.0f;
	const std::string awake_label = std::format("{} of {} dynamic awake", phys.awake_body_count, phys.dynamic_body_count);
	ImGui::ProgressBar(awake_share, ImVec2(width, 0.0f), awake_label.c_str());

	std::vector<float> awake(history.size());
	std::ranges::transform(history, awake.begin(), [](const physics::DebugTickSample& s) {
		return static_cast<float>(s.awake_bodies);
	});
	const std::string awake_overlay = std::format("awake, last {} ticks", history.size());
	ImGui::PlotLines(
	    "##phys_awake",
	    awake.data(),
	    static_cast<int>(awake.size()),
	    0,
	    awake_overlay.c_str(),
	    0.0f,
	    FLT_MAX,
	    ImVec2(width, ImGui::GetFontSize() * 3.0f)
	);

	ImGui::SeparatorText("Why awake");
	const uint32_t awake_total = std::accumulate(m_snapshot.awake_reasons.begin(), m_snapshot.awake_reasons.end(), 0u);
	if (ImGui::BeginTable("##phys_reasons", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
		for (size_t r = 0; r < k_phys_reasons.size(); ++r) {
			const uint32_t count = m_snapshot.awake_reasons[r];
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			physSwatch(k_phys_reasons[r].color);
			ImGui::TextUnformatted(k_phys_reasons[r].name);
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("%s", k_phys_reasons[r].meaning);
			}
			ImGui::TableNextColumn();
			ImGui::Text("%u", count);
			ImGui::TableNextColumn();
			physShare(awake_total > 0 ? static_cast<float>(count) / static_cast<float>(awake_total) : 0.0f);
		}
		ImGui::EndTable();
	}

	ImGui::SeparatorText("Sleep and wake");
	uint64_t slept = 0;
	std::array<uint64_t, 4> woken {};
	for (const physics::DebugTickSample& s : history) {
		slept += s.bodies_slept;
		woken[0] += s.woken_approach;
		woken[1] += s.woken_racing;
		woken[2] += s.woken_contact_end;
		woken[3] += s.woken_support_loss;
	}
	if (ImGui::BeginTable("##phys_wake", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
		ImGui::TableSetupColumn("");
		ImGui::TableSetupColumn("Last tick");
		ImGui::TableSetupColumn(std::format("Last {}", history.size()).c_str());
		ImGui::TableHeadersRow();
		const auto row = [](const char* label, const char* tip, size_t now, uint64_t window) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextDisabled("%s", label);
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("%s", tip);
			}
			ImGui::TableNextColumn();
			ImGui::Text("%zu", now);
			ImGui::TableNextColumn();
			ImGui::Text("%llu", static_cast<unsigned long long>(window));
		};
		row("Fell asleep", "Bodies that went to sleep", phys.bodies_slept, slept);
		row("Woken, approached", "Something came close to a sleeper", phys.woken_by_approach, woken[0]);
		row("Woken, racing", "A fast body heading at a sleeper", phys.woken_by_racing, woken[1]);
		row("Woken, contact ended", "A body it touched went away", phys.woken_by_contact_end, woken[2]);
		row("Woken, lost support", "What held it up is gone", phys.woken_by_support_loss, woken[3]);
		ImGui::EndTable();
	}

	const std::vector<physics::DebugAwakeRow>& bodies = m_snapshot.awake;
	ImGui::SeparatorText("Awake bodies");
	if (bodies.empty()) {
		ImGui::TextDisabled("None");
		return;
	}
	if (awake_total > bodies.size()) {
		ImGui::TextColored(k_phys_warn, "First %zu of %u", bodies.size(), awake_total);
	}
	const std::optional<physics::BodyID> selected = physics::Simulator::debugSelectedBody();
	if (selected) {
		if (ImGui::SmallButton("Clear selection##body")) {
			physics::Simulator::setDebugSelectedBody(std::nullopt);
		}
	} else {
		ImGui::TextDisabled("Click a row to box the body in the world");
	}
	if (!ImGui::BeginTable("##phys_awake_bodies", 6, k_phys_list_flags)) {
		return;
	}
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("Body");
	ImGui::TableSetupColumn("Why", ImGuiTableColumnFlags_DefaultSort);
	ImGui::TableSetupColumn("Position", ImGuiTableColumnFlags_NoSort);
	ImGui::TableSetupColumn("Speed m/s", ImGuiTableColumnFlags_PreferSortDescending);
	ImGui::TableSetupColumn("Spin rad/s", ImGuiTableColumnFlags_PreferSortDescending);
	ImGui::TableSetupColumn("Timer", ImGuiTableColumnFlags_PreferSortDescending);
	ImGui::TableHeadersRow();

	static std::vector<size_t> order;
	physSortRows(order, bodies.size(), [&](size_t i, int column) -> double {
		const physics::DebugAwakeRow& row = bodies[i];
		switch (column) {
			case 0: return row.body.slot;
			case 1: return static_cast<double>(row.reason);
			case 3: return row.linear_speed;
			case 4: return row.angular_speed;
			case 5: return row.settled;
			default: return static_cast<double>(i);
		}
	});

	ImGuiListClipper clipper;
	clipper.Begin(static_cast<int>(order.size()));
	while (clipper.Step()) {
		for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
			const physics::DebugAwakeRow& row = bodies[order[static_cast<size_t>(r)]];
			const PhysReason& reason = k_phys_reasons[static_cast<size_t>(row.reason)];
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::PushID(static_cast<int>(row.body.slot));
			const bool is_selected = selected && row.body == *selected;
			if (ImGui::Selectable(
			        std::to_string(row.body.slot).c_str(),
			        is_selected,
			        ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap
			    )) {
				physics::Simulator::setDebugSelectedBody(is_selected ? std::nullopt : std::optional {row.body});
			}
			ImGui::PopID();
			ImGui::TableNextColumn();
			physSwatch(reason.color);
			ImGui::TextUnformatted(reason.name);
			ImGui::TableNextColumn();
			ImGui::Text("%.2f, %.2f, %.2f", row.position.x, row.position.y, row.position.z);
			ImGui::TableNextColumn();
			ImGui::Text("%.3f", row.linear_speed);
			ImGui::TableNextColumn();
			ImGui::Text("%.3f", row.angular_speed);
			ImGui::TableNextColumn();
			ImGui::Text("%3.0f%%", row.settled * 100.0f);
		}
	}
	ImGui::EndTable();
}

void PhysicsWindow::drawDestructionTab(const Profile& phys) {
	const float pool = phys.brick_pool_capacity > 0
	                       ? static_cast<float>(phys.brick_pool_allocated) / static_cast<float>(phys.brick_pool_capacity)
	                       : 0.0f;
	ImGui::PushStyleColor(ImGuiCol_PlotHistogram, physLevelColor(physLevel(pool > 0.9f, pool > 0.75f)));
	const std::string pool_label = std::format("brick pool {} / {}", phys.brick_pool_allocated, phys.brick_pool_capacity);
	ImGui::ProgressBar(
	    pool, ImVec2(std::max(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 20.0f), 0.0f), pool_label.c_str()
	);
	ImGui::PopStyleColor();

	ImGui::SeparatorText("Damage");
	if (physBeginRows("##phys_damage")) {
		physRow("Commands", std::format("{}", phys.damage_commands));
		physRow("Dirty bricks", std::format("{}  {} surface repaired", phys.dirty_bricks, phys.surface_bricks_repaired));
		ImGui::EndTable();
	}

	ImGui::SeparatorText("Connectivity");
	if (physBeginRows("##phys_connectivity")) {
		physRow(
		    "Jobs",
		    std::format(
		        "{} queued  {} dispatched  {} stale",
		        phys.connectivity_jobs,
		        phys.connectivity_jobs_dispatched,
		        phys.connectivity_jobs_stale
		    )
		);
		physRowColored(
		    "Waiting",
		    phys.connectivity_shapes_waiting > 0 ? k_phys_warn : k_phys_good,
		    phys.connectivity_shapes_waiting > 0
		        ? std::format("{} shapes, over the per tick job cap", phys.connectivity_shapes_waiting)
						: "none"
		);
		ImGui::EndTable();
	}

	ImGui::SeparatorText("Fragments");
	if (physBeginRows("##phys_fragments")) {
		physRow("Spawned", std::format("{}  {} pending", phys.fragments_spawned, phys.fragments_pending));
		physRow("Active", std::format("{}  {} sleep locked", phys.fragments_active, phys.fragments_sleep_locked));
		physRow("Removed", std::format("{} despawned  {} evicted", phys.fragments_despawned, phys.fragments_evicted));
		physRow("Static splits", std::format("{}", phys.static_splits_spawned));
		physRowColored(
		    "Failed",
		    phys.fragment_spawn_failures > 0 ? k_phys_bad : k_phys_good,
		    phys.fragment_spawn_failures > 0 ? std::format("{}, brick pool full", phys.fragment_spawn_failures) : "none"
		);
		ImGui::EndTable();
	}
}

void PhysicsWindow::drawColorsTab() {
	ImGui::SeparatorText("World");
	if (ImGui::BeginTable("##phys_legend", 2, ImGuiTableFlags_SizingFixedFit)) {
		for (const physics::DebugLegendEntry& entry : physics::debugLegend()) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			physSwatch(physColor(entry.color));
			ImGui::TextUnformatted(entry.name);
			ImGui::TableNextColumn();
			ImGui::TextDisabled("%s", entry.meaning);
		}
		ImGui::EndTable();
	}

	ImGui::SeparatorText("Islands and batches");
	for (uint32_t i = 0; i < 12; ++i) {
		physSwatch(physColor(physics::debugIslandColor(i)));
	}
	ImGui::NewLine();
	ImGui::TextDisabled("Shape color Island: one hue per island, the same hue as its row in Islands.");
	ImGui::TextDisabled("Contact color Constraint batch: one hue per batch. Batches run one after another,");
	ImGui::TextDisabled("so many hues in one pile means many rounds.");
	ImGui::TextDisabled("An orange row in Islands is the deepest island.");

	ImGui::SeparatorText("Phases");
	if (ImGui::BeginTable("##phys_phase_legend", 2, ImGuiTableFlags_SizingFixedFit)) {
		constexpr std::array<const char*, k_phys_phase_count> k_meaning {
		  "Applying voxel damage commands",
		  "Finding pieces that broke off",
		  "Exact contact tests for broad phase pairs",
		  "Matching contacts to last tick's for warm starting",
		  "Waking sleepers that were disturbed",
		  "Turning contacts into constraints",
		  "Grouping touching bodies and coloring batches",
		  "The solver iterations",
		  "Deciding who falls asleep",
		  "Integration, triggers, fragments, publishing"
		};
		for (size_t p = 0; p < k_phys_phase_count; ++p) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			physSwatch(k_phys_phase_colors[p]);
			ImGui::TextUnformatted(k_phys_phase_names[p]);
			ImGui::TableNextColumn();
			ImGui::TextDisabled("%s", k_meaning[p]);
		}
		ImGui::EndTable();
	}
	ImGui::TextDisabled("Red ticks over the graph: a tick over twice the median. White line: the fixed step.");

	ImGui::SeparatorText("Why awake");
	if (ImGui::BeginTable("##phys_reason_legend", 2, ImGuiTableFlags_SizingFixedFit)) {
		for (const PhysReason& reason : k_phys_reasons) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			physSwatch(reason.color);
			ImGui::TextUnformatted(reason.name);
			ImGui::TableNextColumn();
			ImGui::TextDisabled("%s", reason.meaning);
		}
		ImGui::EndTable();
	}
}

void PhysicsWindow::record() {
	const std::vector<physics::DebugTickSample>& history = m_snapshot.history;
	const uint64_t last = m_snapshot.tick_index;
	if (history.empty() || last <= m_recorded_until) {
		return;
	}
	// The first frame of a recording starts at the newest tick, later frames take every tick since
	const uint64_t fresh = m_recorded_until == 0 ? 1 : std::min<uint64_t>(last - m_recorded_until, history.size());
	for (uint64_t k = fresh; k > 0; --k) {
		m_recorded.push_back({.tick = last - k + 1, .sample = history[history.size() - k]});
	}
	m_recorded_until = last;
}

void PhysicsWindow::exportCsv() {
	std::vector<RecordedTick> ticks = m_recorded;
	if (ticks.empty()) {
		const std::vector<physics::DebugTickSample>& history = m_snapshot.history;
		for (size_t i = 0; i < history.size(); ++i) {
			ticks.push_back({.tick = m_snapshot.tick_index - (history.size() - 1 - i), .sample = history[i]});
		}
	}

	std::string tick_csv = "tick,tick_ms";
	for (const char* name : k_phys_phase_names) {
		tick_csv += std::format(",{}_ms", name);
	}
	tick_csv +=
	    ",dynamic,awake,slept,woken_approach,woken_racing,woken_contact_end,woken_support_loss,islands,max_rounds,manifolds,"
	    "constraints,contact_begins,contact_ends\n";
	for (const RecordedTick& t : ticks) {
		const physics::DebugTickSample& s = t.sample;
		tick_csv += std::format("{},{:.4f}", t.tick, s.tick_ms);
		for (const float ms : s.phase_ms) {
			tick_csv += std::format(",{:.4f}", ms);
		}
		tick_csv += std::format(
		    ",{},{},{},{},{},{},{},{},{},{},{},{},{}\n",
		    s.dynamic_bodies,
		    s.awake_bodies,
		    s.bodies_slept,
		    s.woken_approach,
		    s.woken_racing,
		    s.woken_contact_end,
		    s.woken_support_loss,
		    s.islands,
		    s.max_batches,
		    s.manifolds,
		    s.constraints,
		    s.contact_begins,
		    s.contact_ends
		);
	}

	const uint32_t iterations = physics::tunables().solver_iterations;
	std::string island_csv = "island,bodies,constraints,manifolds,joints,rounds,widest_round,cost,max_penetration,impulse,jointed,"
	                         "joint_ms,deepest\n";
	for (size_t i = 0; i < m_snapshot.islands.size(); ++i) {
		const physics::DebugIslandRow& r = m_snapshot.islands[i];
		island_csv += std::format(
		    "{},{},{},{},{},{},{},{},{:.4f},{:.4f},{},{:.4f},{}\n",
		    i,
		    r.bodies,
		    r.constraints,
		    r.manifolds,
		    r.joints,
		    r.batches,
		    r.widest_batch,
		    static_cast<uint64_t>(r.constraints) * iterations,
		    r.max_penetration,
		    r.normal_impulse,
		    r.jointed ? 1 : 0,
		    r.jointed_ms,
		    r.sets_wave_count ? 1 : 0
		);
	}

	std::string manifold_csv = "shape_a,shape_b,pair,points,max_penetration,impulse,island\n";
	for (const physics::DebugManifoldRow& r : m_snapshot.manifolds) {
		manifold_csv += std::format(
		    "{},{},{},{},{:.4f},{:.4f},{}\n",
		    r.pair.a.shape.slot,
		    r.pair.b.shape.slot,
		    physPairName(r.type),
		    r.contacts,
		    r.max_penetration,
		    r.normal_impulse,
		    r.island == physics::k_debug_no_island ? std::string {} : std::to_string(r.island)
		);
	}

	std::string awake_csv = "body,why,x,y,z,speed,spin,timer\n";
	for (const physics::DebugAwakeRow& r : m_snapshot.awake) {
		awake_csv += std::format(
		    "{},{},{:.3f},{:.3f},{:.3f},{:.4f},{:.4f},{:.3f}\n",
		    r.body.slot,
		    k_phys_reasons[static_cast<size_t>(r.reason)].name,
		    r.position.x,
		    r.position.y,
		    r.position.z,
		    r.linear_speed,
		    r.angular_speed,
		    r.settled
		);
	}

	const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
	const std::string stem = std::format("cache://exports/physics-{:%Y%m%d-%H%M%S}", std::chrono::current_zone()->to_local(now));
	auto& assets = assets::AssetManager::get();
	const bool saved = assets.saveBytes(stem + "-ticks.csv", physCsvBytes(tick_csv)) &&
	                   assets.saveBytes(stem + "-islands.csv", physCsvBytes(island_csv)) &&
	                   assets.saveBytes(stem + "-manifolds.csv", physCsvBytes(manifold_csv)) &&
	                   assets.saveBytes(stem + "-awake.csv", physCsvBytes(awake_csv));
	m_export_failed = !saved;
	m_export_status = saved ? std::format("saved {}-*.csv, {} ticks", stem, ticks.size()) : "export failed, see the log";
}

}

#endif

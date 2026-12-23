/**
 * @file census_extension.cpp
 * @brief Answers RequestNodeCensus with the engine's node trees and a count by type of the active editor tab.
 */

#include "census/census_events.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <memory>
#include <toast/events/listener.hpp>
#include <toast/extensions/extension.hpp>
#include <toast/reflect/reflect_node.hpp>
#include <toast/services.hpp>
#include <toast/world/node.hpp>
#include <toast/world/node_owner.hpp>
#include <toast/world/owners.hpp>

#if !defined(CENSUS_NO_EDITOR)
#include <editor/workspace_host.hpp>
#endif

namespace census {

//! [owners]
auto listOwners() -> std::vector<event::CensusOwner> {
	std::vector<event::CensusOwner> result;
	toast::owners::forEach([&](toast::UID /*handle*/, toast::INodeOwner& owner) {
		result.push_back({
		  .name = owner.name(),
		  .drawn = owner.participatesIn(toast::NodeOwnerParticipation::render),
		  .advancing = owner.isAdvancing(),
		});
	});
	return result;
}

//! [owners]

//! [count]
// Runs on the main thread between tick phases (inside the event poll), so nothing adds or removes
// children while we walk and the lock-free children() is safe.
void countTree(const toast::Node& node, bool include_disabled, std::map<std::string, u32>& counts, u32& total) {
	if (!include_disabled && !node.enabled()) {
		return;    // a disabled node's children are disabled too
	}
	if (const toast::NodeInfo* info = node.info()) {
		++counts[std::string(info->type)];
		++total;
	}
	for (const toast::Box<toast::Node>& child : node.children()) {
		if (child.exists()) {
			countTree(*child, include_disabled, counts, total);
		}
	}
}

void fillCounts(event::NodeCensusReport& report, bool include_disabled) {
#if !defined(CENSUS_NO_EDITOR)
	// the editor provides this service while it runs; in a game it's null
	auto* host = toast::services::get<editor::IWorkspaceHost>();
	editor::IWorkspace* workspace = host != nullptr ? host->active() : nullptr;
	if (workspace == nullptr) {
		return;
	}
	toast::Box<toast::Node> root = workspace->root();
	if (!root.exists()) {
		return;
	}

	std::map<std::string, u32> counts;
	countTree(*root, include_disabled, counts, report.total);
	report.tree = std::string(root->name());
	report.types.assign(counts.begin(), counts.end());
	std::ranges::sort(report.types, [](const auto& a, const auto& b) { return a.second > b.second; });
#else
	(void)report;
	(void)include_disabled;
#endif
}

//! [count]

//! [undo]
// Collects first, then changes: enabling a node walks its children, so we don't mutate the tree we iterate.
void collectOfType(const toast::Box<toast::Node>& node, std::string_view type, std::vector<toast::Box<toast::Node>>& out) {
	if (node->info() != nullptr && node->info()->type == type) {
		out.push_back(node);
	}
	for (const toast::Box<toast::Node>& child : node->children()) {
		if (child.exists()) {
			collectOfType(child, type, out);
		}
	}
}

void setTypeEnabled(const event::SetTypeEnabled& e) {
#if !defined(CENSUS_NO_EDITOR)
	auto* host = toast::services::get<editor::IWorkspaceHost>();
	editor::IWorkspace* workspace = host != nullptr ? host->active() : nullptr;
	if (workspace == nullptr || !workspace->root().exists()) {
		return;
	}

	std::vector<toast::Box<toast::Node>> targets;
	collectOfType(workspace->root(), e.type, targets);
	if (targets.empty()) {
		return;
	}

	// one History step for the whole batch; Ctrl+Z puts every node back
	editor::HistoryEntry entry {
	  .operation = editor::HistoryOperation::enable,
	  .subject = std::format("{} every {} ({})", e.enabled ? "Enable" : "Disable", e.type, targets.size()),
	  .previous_value = e.enabled ? "off" : "on",
	  .current_value = e.enabled ? "on" : "off",
	};
	workspace->record(std::move(entry), [&] {
		for (toast::Box<toast::Node>& node : targets) {
			node->enabled(e.enabled);
		}
	});
	workspace->refreshHierarchy();
#else
	(void)e;
#endif
}

//! [undo]

//! [extension]
class CensusExtension final : public toast::Extension {
public:
	void init(toast::ExtensionContext& /*ctx*/) override {
		m_listener = std::make_unique<event::Listener>();
		m_listener->subscribe<event::RequestNodeCensus>([this](const event::RequestNodeCensus& e) {
			event::NodeCensusReport report;
			report.request = ++m_requests;
			report.owners = listOwners();
			fillCounts(report, e.include_disabled);
			event::send<event::NodeCensusReport>(std::move(report));    // delivered next poll, C++ and C# alike
		});
		m_listener->subscribe<event::SetTypeEnabled>([](const event::SetTypeEnabled& e) { setTypeEnabled(e); });
	}

	void destroy(toast::ExtensionContext& /*ctx*/) override { m_listener.reset(); }

private:
	std::unique_ptr<event::Listener> m_listener;
	u32 m_requests = 0;
};

//! [extension]

}

//! [export]
// A plain C function the editor extension calls directly through IEditorHost.Export. CENSUS_API is
// the export macro the toast.extension rule makes from the manifest's namespace.
extern "C" CENSUS_API auto census_owner_count() -> int {
	int count = 0;
	toast::owners::forEach([&](toast::UID, toast::INodeOwner&) { ++count; });
	return count;
}

//! [export]

TOAST_EXTENSION(census::CensusExtension)

// The PathPointsTool from the gizmos manual page (docs/pages/manual/gizmos.md),
// registered with the editor while one is running.

#include "path.hpp"

#include <memory>
#include <toast/extensions/extension.hpp>

#if PATHS_HAS_EDITOR
#include <editor/workspace_host.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <toast/debug/gizmo.hpp>
#include <toast/hash.hpp>
#include <toast/services.hpp>
#endif

namespace paths {

#if PATHS_HAS_EDITOR
// [tool]
class PathPointsTool final : public editor::IWorkspaceTool {
public:
	void tick(editor::IWorkspace& ws) override {
		auto path = ws.focused().as<Path>();
		if (!path.exists() || !toast::gizmo::active()) {
			return;
		}
		const glm::mat4 world = path->getWorldTransform();
		for (usize i = 0; i < path->points.size(); ++i) {
			u64 id = path->uid().data();
			toast::hashCombine(id, i);

			// translation only, so delta comes back in world space
			const glm::vec3 at = glm::vec3(world * glm::vec4(path->points[i], 1.0F));
			const auto r = toast::gizmo::translate(id, glm::translate(glm::mat4(1.0F), at), ws.translateSnap());
			if (r.started) {
				m_before = path->points;
			}
			if (r.dragging) {
				const glm::vec3 moved = at + r.delta;
				path->points[i] = glm::vec3(glm::inverse(world) * glm::vec4(moved, 1.0F));
			}
			if (r.released) {
				commit(ws, *path);
			}
		}
	}

private:
	void commit(editor::IWorkspace& ws, Path& path) {
		// record() snapshots, runs the lambda, snapshots again. Put the old value
		// back first so the "before" snapshot really is from before the drag
		const auto after = path.points;
		path.points = m_before;
		ws.record({.operation = editor::HistoryOperation::change_value, .node = path.uid(), .subject = "Path point moved"}, [&] {
			path.points = after;
		});
	}

	std::vector<glm::vec3> m_before;
};

// [tool]
#endif

class PathsExtension : public toast::Extension {
public:
	void tick(toast::ExtensionContext& /*ctx*/) override {
#if PATHS_HAS_EDITOR
		// the host comes and goes with the editor, so check every frame like mafia-voxels does
		auto* host = toast::services::get<editor::IWorkspaceHost>();
		if (host == m_host && (host == nullptr || host->instance() == m_instance)) {
			return;
		}
		m_host = host;
		m_instance = host != nullptr ? host->instance() : 0;
		if (host != nullptr) {
			host->registerTool(&m_tool);
		}
#endif
	}

	void unload(toast::ExtensionContext& /*ctx*/) override {
#if PATHS_HAS_EDITOR
		auto* host = toast::services::get<editor::IWorkspaceHost>();
		if (host != nullptr && host == m_host && host->instance() == m_instance) {
			host->unregisterTool(&m_tool);
		}
		m_host = nullptr;
#endif
	}

#if PATHS_HAS_EDITOR

private:
	PathPointsTool m_tool;
	editor::IWorkspaceHost* m_host = nullptr;
	u64 m_instance = 0;
#endif
};

}

TOAST_EXTENSION(paths::PathsExtension)

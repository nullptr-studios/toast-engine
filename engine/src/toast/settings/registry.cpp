/**
 * @file registry.cpp
 * @ingroup api_settings
 */

#include "registry.hpp"

#include <ranges>
#include <toast/log.hpp>

namespace toast::params {

auto Registry::get() -> Registry& {
	static Registry instance;
	return instance;
}

auto Registry::groups() const -> std::vector<GroupBase*> {
	return detail::liveGroups();
}

auto Registry::findGroup(std::string_view name) const -> GroupBase* {
	for (GroupBase* group : detail::liveGroups()) {
		if (group->name() == name) {
			return group;
		}
	}
	return nullptr;
}

auto Registry::find(std::string_view path) const -> ParamBase* {
	const usize dot = path.find('.');
	if (dot == std::string_view::npos) {
		return nullptr;
	}
	const GroupBase* group = findGroup(path.substr(0, dot));
	return group != nullptr ? group->find(path.substr(dot + 1)) : nullptr;
}

void Registry::request(std::string path, Value value, Layer layer) {
	const std::lock_guard lock(m_mutex);
	m_pending.push_back({std::move(path), std::move(value), layer});
}

void Registry::setSaveHandler(std::function<void()> handler) {
	const std::lock_guard lock(m_mutex);
	m_save_handler = std::move(handler);
}

void Registry::setRestoreHandler(std::function<void()> handler) {
	const std::lock_guard lock(m_mutex);
	m_restore_handler = std::move(handler);
}

void Registry::setFreshHandler(std::function<void()> handler) {
	const std::lock_guard lock(m_mutex);
	m_fresh_handler = std::move(handler);
}

void Registry::loadFreshGroups() {
	std::function<void()> handler;
	{
		const std::lock_guard lock(m_mutex);
		handler = m_fresh_handler;
	}
	if (handler) {
		handler();
	}
}

void Registry::requestRestore() {
	m_restore_requested = true;
}

void Registry::requestSave() {
	m_save_requested = true;
}

void Registry::setSaveGroupHandler(std::function<void(const std::string&)> handler) {
	const std::lock_guard lock(m_mutex);
	m_save_group_handler = std::move(handler);
}

void Registry::requestSaveGroup(std::string name) {
	const std::lock_guard lock(m_mutex);
	m_save_groups.push_back(std::move(name));
}

void Registry::setLayerPath(Layer layer, std::string path) {
	const std::lock_guard lock(m_mutex);
	m_layer_paths[static_cast<usize>(layer)] = std::move(path);
}

auto Registry::layerPath(Layer layer) const -> std::string {
	const std::lock_guard lock(m_mutex);
	return m_layer_paths[static_cast<usize>(layer)];
}

void Registry::requestClear(std::string path, Layer layer) {
	const std::lock_guard lock(m_mutex);
	m_pending.push_back({std::move(path), std::nullopt, layer});
}

auto Registry::pendingValue(std::string_view path) const -> std::optional<Value> {
	const std::lock_guard lock(m_mutex);
	for (const auto& entry : std::views::reverse(m_pending)) {
		if (entry.path == path) {
			return entry.value;
		}
	}
	return std::nullopt;
}

auto Registry::applyPending() -> usize {
	// Count the pass as started before taking the batch
	// waitForApply() waits for a pass that started after it was called, which then must
	// have seen whatever the waiter queued before calling it
	m_apply_thread = std::this_thread::get_id();
	++m_passes_started;

	// Swap the queue out under the lock and apply it without the lock, so callbacks fired
	// by apply() can queue more writes
	// Those land next frame
	std::vector<Pending> batch;
	{
		const std::lock_guard lock(m_mutex);
		batch.swap(m_pending);
	}

	usize applied = 0;
	for (auto& item : batch) {
		ParamBase* param = find(item.path);
		if (param == nullptr) {
			if (m_reported.insert(item.path).second) {
				TOAST_WARN("Params", "No parameter '{}'", item.path);
			}
			continue;
		}
		// Per-user preferences never live in the shared project files, so a project write is
		// quietly redirected to the saved layer
		// Only layers that reach disk mark the group dirty
		const Layer layer = param->kind() == Kind::user && item.layer == Layer::project ? Layer::saved : item.layer;
		if (!param->setLayer(layer, std::move(item.value))) {
			TOAST_WARN("Params", "'{}' does not take that value", item.path);
			continue;
		}
		if (layer != Layer::runtime && param->group() != nullptr) {
			param->group()->markDirty(layer);
		}
		++applied;
	}

	// Then the deferred requests, in this order:
	// - restore first (it reloads files but keeps dirty layers)
	// - then the full save
	// - then per-group saves
	// Each handler is copied out under the lock and called without it, because handlers call
	// back into the registry
	if (m_restore_requested.exchange(false)) {
		std::function<void()> handler;
		{
			const std::lock_guard lock(m_mutex);
			handler = m_restore_handler;
		}
		if (handler) {
			handler();
		}
	}
	if (m_save_requested.exchange(false)) {
		std::function<void()> handler;
		{
			const std::lock_guard lock(m_mutex);
			handler = m_save_handler;
		}
		if (handler) {
			handler();
		}
	}
	{
		std::vector<std::string> groups;
		std::function<void(const std::string&)> handler;
		{
			const std::lock_guard lock(m_mutex);
			groups.swap(m_save_groups);
			handler = m_save_group_handler;
		}
		if (handler) {
			for (const auto& name : groups) {
				handler(name);
			}
		}
	}
	++m_passes_finished;
	return applied;
}

auto Registry::waitForApply(std::chrono::milliseconds timeout) -> bool {
	// On the apply thread nobody else will run the pass, so run it here
	if (std::this_thread::get_id() == m_apply_thread.load()) {
		applyPending();
		return true;
	}

	// Otherwise wait for the next pass to finish
	// A pass already running may have swapped its batch before our write was queued, so
	// it doesn't count we want started + 1 to be finished
	// Polling at 1 ms is cheap enough for the editor calls that use this
	const u64 wanted = m_passes_started.load() + 1;
	const auto deadline = std::chrono::steady_clock::now() + timeout;
	while (m_passes_finished.load() < wanted) {
		if (std::chrono::steady_clock::now() >= deadline) {
			return false;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	return true;
}

void Registry::setAuthoringLayer(Layer layer) {
	m_authoring = layer == Layer::project ? Layer::project : Layer::saved;
}

auto Registry::commit(ParamBase& param, Value value) -> bool {
	if (!param.accepts(value)) {
		return false;
	}
	const Layer layer = param.kind() == Kind::user ? Layer::saved : m_authoring;
	param.setLayer(layer, std::move(value));
	if (param.group() != nullptr) {
		param.group()->markDirty(layer);
	}
	return true;
}

void Registry::clearRuntime() {
	for (GroupBase* group : detail::liveGroups()) {
		for (ParamBase* param : group->params()) {
			if (param->layerValue(Layer::runtime).has_value()) {
				param->setLayer(Layer::runtime, std::nullopt);
			}
		}
	}
}

auto Registry::dirtyGroups() const -> std::vector<DirtyEntry> {
	std::vector<DirtyEntry> result;
	for (GroupBase* group : detail::liveGroups()) {
		for (const Layer layer : {Layer::project, Layer::saved}) {
			if (group->dirty(layer)) {
				result.push_back({group, layer});
			}
		}
	}
	return result;
}

}

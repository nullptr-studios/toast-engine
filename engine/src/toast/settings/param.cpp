/**
 * @file param.cpp
 * @ingroup api_settings
 */

#include "param.hpp"

#include "group.hpp"
#include "registry.hpp"

#include <toast/log.hpp>

namespace toast::params {

ParamBase::ParamBase(const Info& info)
    : m_name(info.name),
      m_description(info.description),
      m_kind(info.kind),
      m_options(info.options),
      m_requires_restart(info.requires_restart),
      m_asset_type(info.asset_type),
      m_unit(info.unit) {
	// The anchor is the field's address
	// Everything else hangs off it: the Sub prefixes are the Sub ranges that contain it, and
	// the group is the nearest live group below it in memory
	// The field and its Group are still being constructed at this point, which is fine
	// because both lookups only compare addresses
	m_anchor = info.anchor != nullptr ? info.anchor : this;
	const std::string prefix = detail::prefixFor(m_anchor);
	if (prefix.empty()) {
		m_id = std::string {info.id.text};
		m_hash = info.id.hash;
	} else {
		m_id = prefix + "." + std::string {info.id.text};
		m_hash = fnv1a(m_id);
	}

	// A duplicate id is refused by add()
	// the param then lives on outside any index, so files and the console never see it
	m_group = detail::locateGroup(m_anchor);
	if (m_group != nullptr && !m_group->add(*this)) {
		m_group = nullptr;
	}
}

ParamBase::~ParamBase() {
	if (m_group != nullptr) {
		m_group->remove(*this);
	}
}

void ParamBase::onChangeValue(std::function<void(const Value&)> callback) {
	m_callbacks.push_back(std::move(callback));
}

auto ParamBase::setLayer(Layer layer, std::optional<Value> value) -> bool {
	const bool acceptable = !value.has_value() || accepts(*value);
	m_layers[static_cast<usize>(layer)] = std::move(value);
	resolve();
	return acceptable;
}

void ParamBase::request(Value value, Layer layer) {
	if (m_group == nullptr) {
		TOAST_WARN("Params", "'{}' is not in a group so it cannot be requested", m_id);
		return;
	}
	Registry::get().request(std::string {m_group->name()} + "." + m_id, std::move(value), layer);
}

void ParamBase::resolve() {
	// Highest layer wins, but only if the param takes its value
	// A bad entry in the saved file falls through to the project value instead of blocking it
	// Kind::user params ignore the project layer entirely, so a teammate's
	// preference committed to config:// can't leak into yours
	// With nothing usable the default is applied, which also resets the field when the last layer is cleared.
	constexpr std::array<Layer, k_layer_count> priority {Layer::runtime, Layer::saved, Layer::project};
	for (const Layer layer : priority) {
		if (layer == Layer::project && m_kind == Kind::user) {
			continue;
		}
		const auto& stored = m_layers[static_cast<usize>(layer)];
		if (stored.has_value() && apply(*stored)) {
			return;
		}
	}
	apply(defaultValue());
}

auto ParamBase::snapshot() const -> Value {
	const std::lock_guard lock(m_snapshot_mutex);
	return m_snapshot;
}

void ParamBase::publish(Value current) {
	const std::lock_guard lock(m_snapshot_mutex);
	m_snapshot = std::move(current);
}

void ParamBase::notify() {
	if (m_callbacks.empty()) {
		return;
	}
	const Value current = value();
	for (const auto& callback : m_callbacks) {
		callback(current);
	}
}

}

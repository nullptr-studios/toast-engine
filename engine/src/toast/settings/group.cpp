/**
 * @file group.cpp
 * @ingroup api_settings
 */

#include "group.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <toast/log.hpp>
#include <utility>

namespace toast::params {
namespace _detail {

/// Address range of a live Sub and the prefix it adds
struct PrefixRange {
	uintptr_t start;       ///< Address of the Sub
	usize size;            ///< `sizeof(Derived)`
	std::string prefix;    ///< Prefix without the dot
};

/**
 * @brief Everything the settings system knows about live groups, behind one mutex
 *
 * Params find their group and prefix by address, so groups are kept in a
 * map sorted by address. The directory is a function-local static, which
 * makes it safe to use from static Group instances in any translation unit
 * or extension.
 */
struct Directory {
	std::mutex mutex;                          ///< Guards every member below
	std::map<uintptr_t, GroupBase*> groups;    ///< Live groups by address, for locateGroup()
	std::vector<GroupBase*> order;             ///< Live groups in construction order
	std::vector<GroupBase*> fresh;             ///< Groups not loaded from disk yet; drained by takeFreshGroups()
	std::vector<PrefixRange> prefixes;         ///< Live Sub ranges
};

/// @brief Returns the one Directory, created on first use
/// @return The directory, which lives until the process exits
static auto directory() -> Directory& {
	static Directory instance;
	return instance;
}

}

using namespace _detail;

namespace detail {

void addPrefix(const void* start, usize size, std::string_view prefix) {
	auto& dir = directory();
	const std::lock_guard lock(dir.mutex);
	dir.prefixes.push_back({reinterpret_cast<uintptr_t>(start), size, std::string {prefix}});
}

void removePrefix(const void* start) {
	auto& dir = directory();
	const std::lock_guard lock(dir.mutex);
	std::erase_if(dir.prefixes, [start](const PrefixRange& range) { return range.start == reinterpret_cast<uintptr_t>(start); });
}

auto locateGroup(const void* address) -> GroupBase* {
	auto& dir = directory();
	const std::lock_guard lock(dir.mutex);
	// The first group strictly above the address, then step back one
	// that's the group whose start is closest at or below
	// Fields live inside their group's object, so this finds the owner without knowing its size
	const auto at = reinterpret_cast<uintptr_t>(address);
	auto it = dir.groups.upper_bound(at);
	if (it == dir.groups.begin()) {
		return nullptr;
	}
	return std::prev(it)->second;
}

auto prefixFor(const void* address) -> std::string {
	auto& dir = directory();
	const std::lock_guard lock(dir.mutex);
	const auto at = reinterpret_cast<uintptr_t>(address);

	// Collect every Sub range that contains the field, then order them largest first
	// An outer Sub is always bigger than the Subs nested in it, so size order is nesting order and the prefixes join outside-in
	std::vector<const PrefixRange*> containing;
	for (const auto& range : dir.prefixes) {
		if (at >= range.start && at < range.start + range.size) {
			containing.push_back(&range);
		}
	}
	std::ranges::sort(containing, [](const PrefixRange* a, const PrefixRange* b) { return a->size > b->size; });

	std::string result;
	for (const auto* range : containing) {
		if (!result.empty()) {
			result += '.';
		}
		result += range->prefix;
	}
	return result;
}

auto takeFreshGroups() -> std::vector<GroupBase*> {
	auto& dir = directory();
	const std::lock_guard lock(dir.mutex);
	return std::exchange(dir.fresh, {});
}

auto liveGroups() -> std::vector<GroupBase*> {
	auto& dir = directory();
	const std::lock_guard lock(dir.mutex);
	return dir.order;
}

}

GroupBase::GroupBase(std::string_view name) : m_name(name) {
	auto& dir = directory();
	const std::lock_guard lock(dir.mutex);
	for (const GroupBase* other : dir.order) {
		if (other->name() == name) {
			TOAST_WARN("Params", "A second group named '{}' is live; lookups by name find the first", name);
			break;
		}
	}
	dir.groups.emplace(reinterpret_cast<uintptr_t>(this), this);
	dir.order.push_back(this);
	dir.fresh.push_back(this);
}

GroupBase::~GroupBase() {
	auto& dir = directory();
	const std::lock_guard lock(dir.mutex);
	dir.groups.erase(reinterpret_cast<uintptr_t>(this));
	std::erase(dir.order, this);
	std::erase(dir.fresh, this);
}

auto GroupBase::find(std::string_view id) const -> ParamBase* {
	const auto it = m_by_hash.find(fnv1a(id));
	if (it == m_by_hash.end() || it->second->id() != id) {
		return nullptr;
	}
	return it->second;
}

auto GroupBase::operator[](std::string_view id) const -> ParamBase& {
	ParamBase* param = find(id);
	if (param == nullptr) {
		throw std::out_of_range(std::string {"no parameter '"} + std::string {id} + "' in group '" + std::string {m_name} + "'");
	}
	return *param;
}

auto GroupBase::findByAnchor(const void* anchor) const -> ParamBase* {
	const auto it = m_by_anchor.find(anchor);
	return it == m_by_anchor.end() ? nullptr : it->second;
}

void GroupBase::adopt(std::unique_ptr<ParamBase> param) {
	m_owned.push_back(std::move(param));
}

namespace detail {

void adopt(const void* anchor, std::unique_ptr<ParamBase> param) {
	if (GroupBase* group = locateGroup(anchor)) {
		group->adopt(std::move(param));
	} else {
		TOAST_ERROR("Params", "'{}' is not declared inside a Group and was dropped", param->id());
	}
}

auto paramAt(const void* anchor) -> ParamBase* {
	GroupBase* group = locateGroup(anchor);
	ParamBase* param = group != nullptr ? group->findByAnchor(anchor) : nullptr;
	if (param == nullptr) {
		throw std::out_of_range("of(): the address is not a declared parameter");
	}
	return param;
}

}

auto GroupBase::add(ParamBase& param) -> bool {
	if (m_by_hash.contains(param.hash())) {
		TOAST_ERROR("Params", "Duplicate parameter id '{}' in group '{}'; the first declaration is kept", param.id(), m_name);
		return false;
	}
	m_by_hash.emplace(param.hash(), &param);
	m_by_anchor.emplace(param.anchor(), &param);
	m_params.push_back(&param);
	return true;
}

void GroupBase::remove(ParamBase& param) {
	if (const auto it = m_by_hash.find(param.hash()); it != m_by_hash.end() && it->second == &param) {
		m_by_hash.erase(it);
		m_by_anchor.erase(param.anchor());
		std::erase(m_params, &param);
	}
}

}

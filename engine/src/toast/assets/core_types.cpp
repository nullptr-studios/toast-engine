/**
 * @file core_types.cpp
 * @ingroup api_assets
 */

#include "core_types.hpp"

namespace assets {
void Asset::addRef() noexcept {
	m_ref_count.fetch_add(1, std::memory_order_relaxed);
}

namespace _detail {
/// Set during AssetManager teardown so stray handles don't release assets that are about to leak
static std::atomic_bool g_freeing_all {false};
}

using namespace _detail;

void Asset::setFreeingAll(bool freeing) noexcept {
	g_freeing_all.store(freeing, std::memory_order_release);
}

auto Asset::freeingAll() noexcept -> bool {
	return g_freeing_all.load(std::memory_order_acquire);
}

void Asset::release() noexcept {
	m_ref_count.fetch_sub(1, std::memory_order_relaxed);
}

auto Asset::refCount() const noexcept -> u32 {
	return m_ref_count.load(std::memory_order_relaxed);
}

HandleBase::HandleBase(Asset* asset) : m_asset(asset) {
	if (m_asset) {
		m_asset->addRef();
	}
}

HandleBase::HandleBase(Asset* asset, toast::UID uid, std::string_view uri) : m_asset(asset), m_uid(uid), m_uri(uri) {
	if (m_asset) {
		m_asset->addRef();
	}
}

HandleBase::~HandleBase() {
	if (m_asset && !Asset::freeingAll()) {
		m_asset->release();
	}
}

HandleBase::HandleBase(const HandleBase& other) : m_asset(other.m_asset), m_uid(other.m_uid), m_uri(other.m_uri) {
	if (m_asset) {
		m_asset->addRef();
		dispatchOnChange();
	}
}

auto HandleBase::operator=(const HandleBase& other) -> HandleBase& {
	if (this != &other) {
		if (m_asset && !Asset::freeingAll()) {
			m_asset->release();
		}
		m_asset = other.m_asset;
		m_uid = other.m_uid;
		m_uri = other.m_uri;
		if (m_asset) {
			m_asset->addRef();
		}
		dispatchOnChange();
	}
	return *this;
}

HandleBase::HandleBase(HandleBase&& other) noexcept : m_asset(other.m_asset), m_uid(other.m_uid), m_uri(other.m_uri) {
	dispatchOnChange();
	other.m_asset = nullptr;
}

auto HandleBase::operator=(HandleBase&& other) noexcept -> HandleBase& {
	if (this != &other) {
		if (m_asset && !Asset::freeingAll()) {
			m_asset->release();
		}
		m_asset = other.m_asset;
		m_uid = other.m_uid;
		m_uri = other.m_uri;
		other.m_asset = nullptr;
		dispatchOnChange();
	}
	return *this;
}

void HandleBase::onChangeCallback(std::function<void()>&& callback) {
	while (m_pending_lock.test_and_set(std::memory_order_acquire)) {
		m_pending_lock.wait(true, std::memory_order_relaxed);
	}
	m_pending.push_back(std::move(callback));
	m_pending_lock.clear(std::memory_order_release);
	m_pending_lock.notify_one();
}

auto HandleBase::hasValue() const noexcept -> bool {
	return m_asset != nullptr;
}

auto HandleBase::get() noexcept -> Asset& {
	return *m_asset;
}

auto HandleBase::get() const noexcept -> const Asset& {
	return *m_asset;
}

auto HandleBase::operator->() noexcept -> Asset* {
	return m_asset;
}

auto HandleBase::operator->() const noexcept -> const Asset* {
	return m_asset;
}

void HandleBase::dispatchOnChange() {
	// double buffer: take whatever was added since the last dispatch under the lock, then run the active
	// list without it. Anything added while the callbacks run (from this thread or another) waits in
	// m_pending for the next dispatch, so the vector being iterated never changes under the loop
	std::vector<std::function<void()>> added;
	while (m_pending_lock.test_and_set(std::memory_order_acquire)) {
		m_pending_lock.wait(true, std::memory_order_relaxed);
	}
	added.swap(m_pending);
	m_pending_lock.clear(std::memory_order_release);
	m_pending_lock.notify_one();

	for (auto& callback : added) {
		m_callbacks.push_back(std::move(callback));
	}
	for (auto& callback : m_callbacks) {
		callback();
	}
}

}

/**
 * @file extension.cpp
 * @ingroup api_extensions
 */

#include "extension.hpp"

#include <format>
#include <map>
#include <mutex>
#include <toast/application.hpp>
#include <toast/scripting/lua.hpp>

namespace toast {

auto ExtensionManifest::versionString() const -> std::string {
	return std::format("{}.{}.{}", version[0], version[1], version[2]);
}

ExtensionContext::ExtensionContext(const ExtensionManifest& manifest, ModuleId module, std::filesystem::path assets)
    : m_manifest(&manifest),
      m_module(module),
      m_assets(std::move(assets)) { }

namespace _detail {
/// @return The reload stash (manifest id, then key, then bytes), leaked so it outlives every library
static auto stashes() -> std::map<std::string, std::map<std::string, std::vector<u8>>>& {
	static auto& s = *new std::map<std::string, std::map<std::string, std::vector<u8>>>;    // NOLINT
	return s;
}

/// @return The mutex guarding stashes()
static auto stashMutex() -> std::mutex& {
	static auto& m = *new std::mutex;    // NOLINT
	return m;
}
}

using namespace _detail;

void ExtensionContext::stash(const std::string& key, std::vector<u8> bytes) const {
	std::scoped_lock lock(stashMutex());
	stashes()[m_manifest->id].insert_or_assign(key, std::move(bytes));
}

auto ExtensionContext::takeStash(const std::string& key) const -> std::optional<std::vector<u8>> {
	std::scoped_lock lock(stashMutex());
	auto& mine = stashes()[m_manifest->id];
	auto it = mine.find(key);
	if (it == mine.end()) {
		return std::nullopt;
	}
	auto bytes = std::move(it->second);
	mine.erase(it);
	return bytes;
}

auto ExtensionContext::lua() const -> lua::Namespace {
	return lua::Namespace(m_manifest->ns);
}

auto ExtensionContext::coreUri(std::string_view relative) const -> std::string {
	return std::format("core://{}/{}", m_manifest->name, relative);
}

auto ExtensionContext::pushLayer(std::unique_ptr<ApplicationLayer> layer) -> ApplicationLayer* {
	ModuleScope scope(m_module);
	return toast::pushLayer(std::move(layer));
}

auto engineAbiTag() noexcept -> std::string_view {
	return TOAST_ABI_TAG;
}

}

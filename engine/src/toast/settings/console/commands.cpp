/**
 * @file commands.cpp
 * @ingroup api_console
 */

#include "commands.hpp"

#include <algorithm>
#include <array>
#include <mutex>
#include <toast/log.hpp>
#include <toast/module.hpp>
#include <toast/module_registry.hpp>

namespace toast::console {
namespace _detail {

/// One added command and its owner
struct Owned {
	Command command;    ///< The command
	ModuleId module;    ///< Module that added it
};

/// Registry state
struct State {
	std::mutex mutex;               ///< Guards commands
	std::vector<Owned> commands;    ///< Sorted by name
	bool hooked = false;            ///< Whether the module unload hook is installed
};

/**
 * @brief Returns the state; leaked so it outlives module unload hooks
 * @return The state
 */
static auto state() -> State& {
	static State& s = *new State;
	return s;
}

/// Names the console handles itself; addCommand() refuses them
constexpr std::array<std::string_view, 8> k_builtin {"set", "node", "show", "pin", "hide", "unpin", "restore", "reload"};

/**
 * @brief Checks a command name
 * @param name  Name
 * @return True for lowercase letters, digits, `_` and `.`, starting with a letter
 */
static auto validName(std::string_view name) -> bool {
	if (name.empty() || name.front() < 'a' || name.front() > 'z') {
		return false;
	}
	return std::ranges::all_of(name, [](char c) {
		return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.';
	});
}

}

using namespace _detail;

auto addCommand(Command command) -> bool {
	if (!validName(command.name) || !command.run) {
		TOAST_ERROR("Console", "Command '{}' was not added: it needs a lowercase name and a run function", command.name);
		return false;
	}
	if (std::ranges::find(k_builtin, command.name) != k_builtin.end()) {
		TOAST_ERROR("Console", "Command '{}' was not added: that name is built in", command.name);
		return false;
	}

	auto& s = state();
	std::scoped_lock lock(s.mutex);
	if (!s.hooked) {
		s.hooked = true;
		modules::onUnload("console commands", 15, [](ModuleId id) {
			auto& st = state();
			std::scoped_lock l(st.mutex);
			std::erase_if(st.commands, [&](const Owned& o) { return o.module == id; });
		});
	}
	const ModuleId module = currentModule();
	if (const auto it = std::ranges::find(s.commands, command.name, [](const Owned& o) { return o.command.name; });
	    it != s.commands.end()) {
		if (it->module != module) {
			TOAST_WARN("Console", "Command '{}' was added again by another extension; the new one replaces it", command.name);
		}
		s.commands.erase(it);
	}
	const auto at = std::ranges::lower_bound(s.commands, command.name, {}, [](const Owned& o) { return o.command.name; });
	s.commands.insert(at, {std::move(command), module});
	return true;
}

void removeCommand(std::string_view name) {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	std::erase_if(s.commands, [&](const Owned& o) { return o.command.name == name; });
}

auto commands() -> std::vector<Command> {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	std::vector<Command> out;
	out.reserve(s.commands.size());
	for (const auto& o : s.commands) {
		out.push_back(o.command);
	}
	return out;
}

auto findCommand(std::string_view name) -> Command {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	const auto it = std::ranges::find(s.commands, name, [](const Owned& o) -> std::string_view { return o.command.name; });
	return it != s.commands.end() ? it->command : Command {};
}

}

// Tutorial 6: an extension with a service, events, settings and a console command.
// See docs/pages/tutorials/extension.md.

#include "score_keeper.hpp"
#include "score_settings.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <optional>
#include <toast/events/listener.hpp>
#include <toast/extensions/extension.hpp>
#include <toast/log.hpp>
#include <toast/scripting/lua.hpp>
#include <toast/services.hpp>
#include <toast/settings/console/commands.hpp>

namespace score {

// [settings_instance]
auto settings() -> Settings& {
	static Settings s;
	return s;
}

// [settings_instance]

namespace _detail {

// [command]
static auto runCommand(ScoreKeeper& keeper, std::string_view args) -> toast::console::Result {
	if (args.empty()) {
		return {true, std::format("score = {}", keeper.total())};
	}
	if (args == "reset") {
		keeper.reset();
		return {true, "score = 0"};
	}
	if (args.starts_with("add ")) {
		auto number = args.substr(4);
		number.remove_prefix(std::min(number.find_first_not_of(' '), number.size()));
		i32 points = 0;
		const auto [end, ec] = std::from_chars(number.data(), number.data() + number.size(), points);
		if (number.empty() || ec != std::errc {} || end != number.data() + number.size()) {
			return {false, std::format("'{}' is not a whole number", number)};
		}
		keeper.add(points, "console");
		// the total is updated already; the ScoreChanged event goes out next frame
		return {true, std::format("score = {}", keeper.total())};
	}
	return {false, "usage: score [add <points> | reset]"};
}

static auto completeCommand(std::string_view typed) -> std::vector<toast::console::Entry> {
	std::vector<toast::console::Entry> out;
	if (typed.find(' ') != std::string_view::npos) {
		return out;    // past the first word: nothing to suggest for a number
	}
	for (const std::string_view word : {"add", "reset"}) {
		if (word.starts_with(typed)) {
			out.push_back(
			    {.label = std::string(word),
					 .insert = std::string(word) + (word == "add" ? " " : ""),
					 .kind = toast::console::EntryKind::value}
			);
		}
	}
	return out;
}

// [command]

}

using namespace _detail;

class ScoreExtension : public toast::Extension {
public:
	// [init]
	void init(toast::ExtensionContext& ctx) override {
		// 1. settings: touch the group so it exists now; the engine loads its saved values right after init()
		auto& s = settings();
		m_keeper.configure(s.multiplier, s.goal, s.log_changes);
		toast::params::onChange(s.multiplier, [this](const f32&) { reconfigure(); });
		toast::params::onChange(s.goal, [this](const i32&) { reconfigure(); });
		toast::params::onChange(s.log_changes, [this](const bool&) { reconfigure(); });

		// 2. the service: removed automatically when this extension unloads
		toast::services::provide<IScore>(&m_keeper);

		// 3. Lua: score.add(10, "coin"), score.total(), score.reset()
		auto lua = ctx.lua();
		lua.function("add", [this](i32 points, std::optional<std::string> reason) { m_keeper.add(points, reason.value_or("")); });
		lua.function("total", [this] { return m_keeper.total(); });
		lua.function("reset", [this] { m_keeper.reset(); });

		// 4. the console command, also removed on unload
		toast::console::addCommand({
		  .name = "score",
		  .usage = "score [add <points> | reset]",
		  .description = "Shows, adds to or resets the score",
		  .run = [this](std::string_view args) { return runCommand(m_keeper, args); },
		  .complete = completeCommand,
		});
	}

	// [init]

	// [listen]
	void load(toast::ExtensionContext& /*ctx*/) override {
		// our own events are ordinary events: anyone can listen, including us
		m_listener.subscribe<ScoreGoalReached>("goal", [](ScoreGoalReached& e) {
			TOAST_INFO("Score", "goal of {} reached with {}", e.goal, e.total);
		});
	}

	void unload(toast::ExtensionContext& /*ctx*/) override { m_listener.unsubscribe<ScoreGoalReached>("goal"); }

	// [listen]

private:
	void reconfigure() {
		const auto& s = settings();
		m_keeper.configure(s.multiplier, s.goal, s.log_changes);
	}

	ScoreKeeper m_keeper;
	event::Listener m_listener;
};

}

TOAST_EXTENSION(score::ScoreExtension)

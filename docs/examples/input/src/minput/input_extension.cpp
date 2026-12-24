/**
 * @file input_extension.cpp
 * @brief Wires the input system into the frame and exposes it to Lua.
 */

#include "minput/input.hpp"
#include "minput/input_system.hpp"

#include <toast/extensions/extension.hpp>
#include <toast/scripting/lua.hpp>
#include <toast/settings/group.hpp>

namespace minput {

//! [settings]
struct Settings : toast::params::Group<"minput"> {
	bool log_codes = param(
	    &log_codes, "log_codes", false,
	    {.name = "Log key codes", .kind = toast::params::Kind::debug, .description = "Logs the SDL keycode of every key you press"}
	);
};

auto settings() -> Settings& {
	static Settings s;
	return s;
}

//! [settings]

//! [defaults]
void bindDefaults() {
	Control c;
	for (auto [action, name] : {
	       std::pair {"move_forward",      "w"},
	       {   "move_back",      "s"},
	       {   "move_left",      "a"},
	       {  "move_right",      "d"},
	       {        "jump",  "space"},
	       {        "fire", "mouse1"},
	       {      "sprint", "lshift"}
	}) {
		if (parseControl(name, c)) {
			minput::bind(action, c);
		}
	}
}

//! [defaults]

//! [extension]
class InputExtension final : public toast::Extension {
public:
	void init(toast::ExtensionContext& ctx) override {
		toast::params::onChange(settings().log_codes, [](const bool& v) { InputSystem::get().log_codes = v; });
		InputSystem::get().start();
		bindDefaults();
		bindLua(ctx.lua());
	}

	// window events were delivered just before this; nodes tick right after
	void earlyTick(toast::ExtensionContext& /*ctx*/) override { InputSystem::get().update(); }

	void destroy(toast::ExtensionContext& /*ctx*/) override {
		InputSystem::get().stop();
		InputSystem::get().actions().clear();
	}

private:
	static void bindLua(toast::lua::Namespace lua) {
		lua.function("down", [](std::string action) { return minput::down(action); });
		lua.function("pressed", [](std::string action) { return minput::pressed(action); });
		lua.function("released", [](std::string action) { return minput::released(action); });
		lua.function("axis", [](std::string negative, std::string positive) { return minput::axis(negative, positive); });
		lua.function("bind", [](std::string action, std::string control) {
			Control c;
			if (!parseControl(control, c)) {
				throw toast::lua::Error("unknown control '" + control + "'");
			}
			minput::bind(action, c);    // qualified: plain bind() with std::string arguments finds std::bind
		});
		lua.function("unbind", [](std::string action) { minput::unbind(action); });
	}
};

//! [extension]

}

TOAST_EXTENSION(minput::InputExtension)

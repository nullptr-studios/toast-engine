/**
 * @file input.cpp
 * @brief input.hpp on top of InputSystem, plus the control names.
 */

#include "minput/input.hpp"

#include "minput/input_system.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

namespace minput {

//! [names]
// SDL3 keycodes: printable keys are their lowercase character, everything else is the
// scancode with bit 30 set (SDLK_RIGHT = SDL_SCANCODE_RIGHT | 0x40000000)
namespace _detail {
static constexpr int scancode_key(int scancode) {
	return scancode | (1 << 30);
}

constexpr std::array<std::pair<std::string_view, int>, 13> k_named = {
  {
   {"space", ' '},
   {"return", '\r'},
   {"escape", 0x1B},
   {"tab", '\t'},
   {"backspace", 0x08},
   {"right", scancode_key(79)},
   {"left", scancode_key(80)},
   {"down", scancode_key(81)},
   {"up", scancode_key(82)},
   {"lctrl", scancode_key(224)},
   {"lshift", scancode_key(225)},
   {"lalt", scancode_key(226)},
   {"rshift", scancode_key(229)},
   }
};
}

using namespace _detail;

auto parseControl(std::string_view name, Control& out) -> bool {
	if (name.size() == 6 && name.starts_with("mouse") && name[5] >= '1' && name[5] <= '5') {
		out = {Control::Device::mouse, name[5] - '0'};
		return true;
	}
	if (name.size() == 1 && std::isprint(static_cast<unsigned char>(name[0]))) {
		out = {Control::Device::key, std::tolower(static_cast<unsigned char>(name[0]))};
		return true;
	}
	for (auto [n, code] : k_named) {
		if (n == name) {
			out = {Control::Device::key, code};
			return true;
		}
	}
	return false;
}

//! [names]

void bind(std::string_view action, Control control) {
	InputSystem::get().actions()[std::string(action)].controls.push_back(control);
}

void unbind(std::string_view action) {
	if (auto it = InputSystem::get().actions().find(std::string(action)); it != InputSystem::get().actions().end()) {
		it->second.controls.clear();
	}
}

auto down(std::string_view action) -> bool {
	const ActionState* a = InputSystem::get().find(action);
	return a != nullptr && a->down;
}

auto pressed(std::string_view action) -> bool {
	const ActionState* a = InputSystem::get().find(action);
	return a != nullptr && a->pressed;
}

auto released(std::string_view action) -> bool {
	const ActionState* a = InputSystem::get().find(action);
	return a != nullptr && a->released;
}

auto axis(std::string_view negative, std::string_view positive) -> f32 {
	return (down(positive) ? 1.0F : 0.0F) - (down(negative) ? 1.0F : 0.0F);
}

}

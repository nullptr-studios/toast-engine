/**
 * @file input_system.cpp
 * @brief Window events in, action edges out.
 */

#include "minput/input_system.hpp"

#include <toast/log.hpp>
#include <toast/window/window_events.hpp>

namespace minput {

namespace _detail {

static auto pack(Control c) -> u64 {
	return (static_cast<u64>(c.device) << 32) | static_cast<u32>(c.code);
}

}

using namespace _detail;

auto InputSystem::get() -> InputSystem& {
	static InputSystem system;
	return system;
}

//! [listen]
void InputSystem::start() {
	m_listener = std::make_unique<event::Listener>();

	m_listener->subscribe<event::WindowKey>([this](const event::WindowKey& e) {
		if (e.action == event::window_input_repeated) {
			return false;    // OS key repeat: the key was already down
		}
		if (log_codes && e.action == event::window_input_pressed) {
			TOAST_INFO("Input", "key {} (scancode {})", e.key, e.scancode);
		}
		setHeld({Control::Device::key, e.key}, e.action == event::window_input_pressed);
		return false;    // don't consume: the console and other systems want keys too
	});

	m_listener->subscribe<event::WindowMouseButton>([this](const event::WindowMouseButton& e) {
		setHeld({Control::Device::mouse, e.button}, e.action == event::window_input_pressed);
		return false;
	});

	// alt-tab with a key held would leave it stuck down forever
	m_listener->subscribe<event::WindowFocus>([this](const event::WindowFocus& e) {
		if (!e.focused) {
			releaseAll();
		}
		return false;
	});
}

//! [listen]

void InputSystem::stop() {
	m_listener.reset();    // the destructor unsubscribes everything
	releaseAll();
}

void InputSystem::setHeld(Control control, bool held) {
	if (held) {
		m_held.insert(pack(control));
	} else {
		m_held.erase(pack(control));
	}
}

void InputSystem::releaseAll() {
	m_held.clear();
}

//! [update]
void InputSystem::update() {
	for (auto& [name, action] : m_actions) {
		bool now = false;
		for (const Control& c : action.controls) {
			now = now || m_held.contains(pack(c));
		}
		action.pressed = now && !action.down;
		action.released = !now && action.down;
		action.down = now;
	}
}

//! [update]

auto InputSystem::find(std::string_view action) const -> const ActionState* {
	auto it = m_actions.find(std::string(action));
	return it == m_actions.end() ? nullptr : &it->second;
}

}

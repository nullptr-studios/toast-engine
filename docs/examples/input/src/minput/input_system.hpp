/**
 * @file input_system.hpp
 * @brief The state behind input.hpp: raw control state from window events, folded into actions once per frame.
 */

#pragma once

#include "minput/input.hpp"

#include <memory>
#include <toast/events/listener.hpp>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace minput {

//! [state]
struct ActionState {
	std::vector<Control> controls;
	bool down = false;
	bool pressed = false;     ///< down this frame, up the frame before
	bool released = false;    ///< up this frame, down the frame before
};

class InputSystem {
public:
	static auto get() -> InputSystem&;

	/// Subscribes to the window events. Called from the extension's init().
	void start();
	/// Drops the subscriptions and every held control.
	void stop();
	/// Folds raw control state into the actions. Called from earlyTick(), before any node ticks.
	void update();

	auto actions() -> std::unordered_map<std::string, ActionState>& { return m_actions; }

	auto find(std::string_view action) const -> const ActionState*;

	bool log_codes = false;

private:
	void setHeld(Control control, bool held);
	void releaseAll();

	std::unique_ptr<event::Listener> m_listener;    ///< Lives between start() and stop()
	std::unordered_set<u64> m_held;                 ///< Controls that are down, packed as device << 32 | code
	std::unordered_map<std::string, ActionState> m_actions;
};

//! [state]

}

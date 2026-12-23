/**
 * @file window_events.hpp
 * @author Xein
 * @date 06 May 25
 * @api TOAST_API
 * @brief Window and raw input events
 *
 * The player's SDLWindow sends these during the window phase of the frame.
 * In the editor, the editor forwards its viewport input as the same events
 * through the C events API (`proto.events.WindowKey` and so on), which is
 * why most of them have protobuf traits in window_events.cpp.
 *
 * @code
 * event::Listener listener;
 * listener.subscribe<event::WindowResize>([](const event::WindowResize& e) {
 *     swapchain.resize(e.width, e.height);    // pixels
 *     return false;                           // let others see it too
 * });
 * @endcode
 *
 * Key codes and mods are SDL3's (`SDL_Keycode`, `SDL_Scancode`, `SDL_Keymod`);
 * mouse buttons are SDL's (1 left, 2 middle, 3 right).
 *
 * @ingroup api_window
 * @see @ref manual_window, @ref manual_events
 */

#pragma once

#include <string>
#include <toast/events/event.hpp>
#include <toast/types.hpp>
#include <vector>

namespace event {

constexpr int window_input_released = 0;               ///< Key or button action: released
constexpr int window_input_pressed = 1;                ///< Key or button action: pressed
constexpr int window_input_repeated = 2;               ///< Key action: OS key repeat

constexpr int window_input_device_disconnected = 0;    ///< Device state: unplugged
constexpr int window_input_device_connected = 1;       ///< Device state: plugged in

/// Asks the whole application to quit
struct ExitApplication : Event<ExitApplication> { };

/// The user clicked a window's close button
struct WindowClose : Event<WindowClose> {
	/// SDL Window id
	u32 window_id;

	/**
	 * @brief Makes the event
	 * @param window_id  SDL window id
	 */
	explicit WindowClose(u32 window_id) : window_id(window_id) { }
};

/// Files were dragged onto the window
struct WindowDrop : Event<WindowDrop> {
	///< Dropped paths
	std::vector<std::string> files;

	/**
	 * @brief Makes the event
	 * @param input_files  Dropped paths
	 */
	explicit WindowDrop(std::vector<std::string>&& input_files) : files(std::move(input_files)) { }
};

/**
 * @brief A key changed state
 *
 * F11 and Alt + F4 are reserved by the window and won't arrive to the engine
 */
struct WindowKey : Event<WindowKey> {
	int key;         ///< `SDL_Keycode` (layout-dependent)
	int scancode;    ///< `SDL_Scancode` (physical position)
	int action;      ///< window_input_released, _pressed or _repeated
	int mods;        ///< `SDL_Keymod` bits

	                 // ...

	/**
	 * @brief Makes the event
	 * @param key       Key code
	 * @param scancode  Scan code
	 * @param action    Action
	 * @param mods      Modifiers
	 */
	WindowKey(int key, int scancode, int action, int mods) : key(key), scancode(scancode), action(action), mods(mods) { }
};

/// One typed character, only while text input is on
struct WindowChar : Event<WindowChar> {
	/// Unicode code point
	unsigned key;

	/**
	 * @brief Makes the event
	 * @param key  Code point
	 */
	WindowChar(unsigned key) : key(key) { }
};

/// The mouse moved, at most one per frame from SDLWindow, while the mouse is locked it's a virtual position that isn't clamped
struct WindowMousePosition : Event<WindowMousePosition> {
	/// X position in pixels from the window's left edge
	f32 x, y;
	/** @var y
	 * Y position in pixels from the window's top edge, growing downwards
	 */

	/**
	 * @brief Makes the event
	 * @param x_pos  X in pixels
	 * @param y_pos  Y in pixels
	 */
	WindowMousePosition(f32 x_pos, f32 y_pos) : x(x_pos), y(y_pos) { }
};

/// A mouse button changed state
struct WindowMouseButton : Event<WindowMouseButton> {
	/// SDL button index: 1 left, 2 middle, 3 right
	int button, action, mods;
	/** @var action
	 * window_input_released or window_input_pressed; buttons never repeat
	 */
	/** @var mods
	 * `SDL_Keymod` bits held when the button changed
	 */

	/**
	 * @brief Makes the event
	 * @param button  SDL button
	 * @param action  0 released, 1 pressed
	 * @param mods    Modifiers at the time
	 */
	WindowMouseButton(int button, int action, int mods) : button(button), action(action), mods(mods) { }
};

/// The wheel or trackpad scrolled
struct WindowMouseScroll : Event<WindowMouseScroll> {
	/// Horizontal scroll amount
	f32 x, y;
	/** @var y
	 * Vertical scroll amount, positive is away from the user
	 */

	/**
	 * @brief Makes the event
	 * @param x_offset  Horizontal amount
	 * @param y_offset  Vertical amount
	 */
	WindowMouseScroll(f32 x_offset, f32 y_offset) : x(x_offset), y(y_offset) { }
};

/**
 * @brief The drawable size changed
 *
 * m_listener.Subscribe<WindowResize>([](WindowResize* e)->bool {
 *   glViewport(0, 0, e->width, e->height);
 * });
 */
struct WindowResize : Event<WindowResize> {
	/// New width in pixels
	int width, height;
	/** @var height
	 * New height in pixels
	 */

	/**
	 * @brief Makes the event
	 * @param width   Pixels
	 * @param height  Pixels
	 */
	WindowResize(int width, int height) : width(width), height(height) { }
};

/// The display scale changed, such as after moving to another monitor, also sent once when the window is made
struct WindowDisplayScale : Event<WindowDisplayScale> {
	/// New scale, 1.0 at 96 DPI
	f32 scale;

	/**
	 * @brief Makes the event
	 * @param scale  Scale
	 */
	explicit WindowDisplayScale(f32 scale) : scale(scale) { }
};

/// Sent by the game to lock (hide and confine) or free the mouse, for mouse-look
struct WindowMouseLock : Event<WindowMouseLock> {
	/// True to lock the mouse, false to free it
	bool locked;

	/**
	 * @brief Makes the event
	 * @param locked  True to lock
	 */
	explicit WindowMouseLock(bool locked) : locked(locked) { }
};

/// The window gained or lost keyboard focus
struct WindowFocus : Event<WindowFocus> {
	///< True when gained
	bool focused;

	/**
	 * @brief Makes the event
	 * @param focused  True when gained
	 */
	explicit WindowFocus(bool focused) : focused(focused) { }
};

/// The display's HDR state changed, same fields as toast::window::DisplayHdr
struct WindowHdr : Event<WindowHdr> {
	bool enabled;     ///< HDR on
	f32 sdr_white;    ///< SDR white level
	f32 headroom;     ///< Headroom over SDR white

	                  // ...

	/**
	 * @brief Makes the event
	 * @param enabled    HDR on
	 * @param sdr_white  SDR white level
	 * @param headroom   Headroom
	 */
	WindowHdr(bool enabled, f32 sdr_white, f32 headroom) : enabled(enabled), sdr_white(sdr_white), headroom(headroom) { }
};

/// Sent by the debug overlay when it wants a free cursor (true) or gives it back (false), overrides WindowMouseLock while owned
struct DebugOverlayCursor : Event<DebugOverlayCursor> {
	/// True while the overlay needs the cursor
	bool owned;

	/**
	 * @brief Makes the event
	 * @param owned  True while owned
	 */
	explicit DebugOverlayCursor(bool owned) : owned(owned) { }
};

/// Sent by the debug overlay to say it's consuming mouse or keyboard input, so the game can ignore it
struct DebugOverlayCapture : Event<DebugOverlayCapture> {
	bool mouse;       ///< Overlay wants the mouse
	bool keyboard;    ///< Overlay wants the keyboard

	                  // ...

	/**
	 * @brief Makes the event
	 * @param mouse     Mouse captured
	 * @param keyboard  Keyboard captured
	 */
	DebugOverlayCapture(bool mouse, bool keyboard) : mouse(mouse), keyboard(keyboard) { }
};

}

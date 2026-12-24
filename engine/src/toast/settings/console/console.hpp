/**
 * @file console.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief The in-game developer console: F12 opens a command line for params and nodes
 *
 * The console lives in the engine but draws nothing. It owns the input line,
 * history, completions and log, and hands a renderer extension a View each frame
 * to draw (see layout.hpp). Commands themselves are in Model.
 *
 * @ingroup api_console
 */

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <limits>
#include <mutex>
#include <set>
#include <string>
#include <toast/events/listener.hpp>
#include <toast/export.hpp>
#include <toast/settings/console/line_editor.hpp>
#include <toast/settings/console/model.hpp>
#include <toast/types.hpp>
#include <utility>
#include <vector>

namespace toast::console {

/// A copy of everything a renderer needs to draw the console for one frame
struct View {
	bool open = false;        ///< Whether the input bar and popup show, pins and the last message show either way
	std::string text;         ///< The input line, UTF-8
	usize cursor = 0;         ///< Byte offset of the cursor in @ref text
	Completion completion;    ///< Suggestions for the word under the cursor
	usize selected = 0;       ///< Highlighted entry in @ref completion
	std::vector<std::pair<bool, std::string>> log;             ///< The last 8 results, oldest first: (ok, message)

	f64 message_age = std::numeric_limits<f64>::infinity();    ///< Seconds since the last command ran; infinity if none has, lets a
	                                                           ///< renderer fade the last line out after closing

	std::vector<std::string> pins;                             ///< `label = value` lines from `show`, refreshed every 100 ms
};

// clang-format off
/**
 * @brief The developer console: keyboard handling, history and completion around a Model
 *
 * One instance, from get(). The engine attaches it at startup, so F12
 * works in any build. While open it eats every key and character event, so
 * gameplay input doesn't see your typing; sdl_window.cpp also turns SDL
 * text input on and off to match.
 *
 * | Key | Does |
 * |-----|------|
 * | F12 | Opens or closes the console |
 * | Enter | Runs the line and closes the console |
 * | Esc | Closes without running |
 * | Tab, Shift+Tab | Accepts the selected completion; pressed again, cycles forward or back |
 * | Up, Down | Moves the completion selection, or walks the history when the line is empty, you're already in the history, or there's nothing to complete |
 * | Left, Right | Moves one character; with Ctrl, one word (words end at spaces and dots) |
 * | Home, End | Start or end of the line |
 * | Backspace, Delete | Deletes one character |
 * | Ctrl+V | Pastes, with line breaks turned into spaces |
 *
 * History keeps the last 200 lines and skips a line identical to the one
 * before it. The log keeps the last 8 results.
 *
 * @threadsafe Public members lock an internal mutex. Key and character
 * events arrive on the main thread; view() is usually called from the
 * render thread.
 *
 * @see Model for the commands, layout() for drawing, @ref manual_console
 */
// clang-format on

class TOAST_API Console {
public:
	Console();
	~Console();

	Console(const Console&) = delete;
	auto operator=(const Console&) -> Console& = delete;

	/// @brief Returns the console
	/// @return The one Console, created on first use
	static auto get() -> Console&;

	/// Subscribes to WindowKey and WindowChar at priority 127, so the console sees input before anything else
	void attach();
	/// Unsubscribes from window input
	void detach();

	/**
	 * @brief Handles a key event
	 *
	 * F12 presses toggle the console. While closed, other keys pass through.
	 * Releases are swallowed only for keys whose press the console took, so
	 * a key held while opening still reaches gameplay when released.
	 *
	 * @param key     SDL keycode
	 * @param action  event::window_input_pressed, _repeated or _released
	 * @param mods    SDL modifier mask
	 * @return True if the console used the event and it should go no further
	 */
	auto onKey(int key, int action, int mods) -> bool;

	/**
	 * @brief Types one character, if the console is open
	 * @param codepoint  Unicode code point
	 * @return True if it was used
	 */
	auto onChar(u32 codepoint) -> bool;

	/**
	 * @brief Says whether the console is open, lock-free
	 * @return True while open
	 */
	[[nodiscard]]
	auto isOpen() const -> bool {
		return m_open.load(std::memory_order_relaxed);
	}

	/// Opens the console without a key press
	void open();
	/// Closes the console
	void close();

	/**
	 * @brief Re-reads pinned values, at most every 100 ms, the engine calls it every frame
	 * @mainthread
	 */
	void updatePins();

	/**
	 * @brief Takes a snapshot to draw
	 * @return A copy of the console's state
	 */
	[[nodiscard]]
	auto view() const -> View;

	/**
	 * @brief Forwards to Model::setAssetCheck()
	 * @param check  Returns false for an asset URI that doesn't resolve
	 */
	void setAssetCheck(std::function<bool(std::string_view)> check);

	/**
	 * @brief Forwards to Model::setNodeRoot()
	 * @param root  Returns the world root
	 */
	void setNodeRoot(std::function<Box<Node>()> root);

	/**
	 * @brief Lets `set` list and toggle a renderer's passes under `renderer.pass`
	 *
	 * @code
	 * // In your renderer extension's init():
	 * toast::console::Console::get().setPassControl({
	 *     .list = [this] { return listPasses(); },              // {"Shadow Map", true}, ...
	 *     .set = [this](std::string_view name, bool on) { enablePass(name, on); },
	 * });
	 * // And in shutdown(), so the console doesn't call into unloaded code:
	 * toast::console::Console::get().setPassControl({});
	 * @endcode
	 *
	 * @param control  The hooks; empty to clear
	 */
	void setPassControl(PassControl control);

	/**
	 * @brief Forwards to Model::setRestart()
	 * @param restart  What `reload` runs
	 */
	void setRestart(std::function<Result()> restart);

private:
	/**
	 * @brief Handles a key while open, caller holds the lock
	 * @param key   SDL keycode
	 * @param mods  SDL modifier mask
	 */
	void handleKey(int key, int mods);
	/// Runs the line, records it in history and the log, and clears it, caller holds the lock
	void execute();

	/**
	 * @brief Accepts or cycles completions (Tab), caller holds the lock
	 * @param backwards  True for Shift+Tab
	 */
	void accept(bool backwards);
	/**
	 * @brief Puts a completion entry into the line, adding a space after variables and functions
	 * @param completion  Where the entry comes from
	 * @param index       Entry to insert
	 * @param text        The line to insert into (the line before cycling started, when cycling)
	 */
	void applyEntry(const Completion& completion, usize index, const std::string& text);

	/**
	 * @brief Moves the highlighted entry, wrapping around
	 * @param step  -1 for up, 1 for down
	 */
	void moveSelection(int step);

	/**
	 * @brief Steps through history, saving the unfinished line on the way in
	 * @param older  True for Up
	 */
	void navigateHistory(bool older);
	/// Recomputes completions for the current line and selects the first
	void refresh();

	mutable std::mutex m_mutex;                         ///< Guards everything below except @ref m_open
	std::atomic<bool> m_open {false};                   ///< Open flag; atomic so isOpen() needs no lock
	LineEditor m_editor;                                ///< The input line
	Model m_model;                                      ///< Commands and completion
	Completion m_completion;                            ///< Current suggestions
	usize m_selected = 0;                               ///< Highlighted suggestion
	std::vector<std::string> m_history;                 ///< Past lines, oldest first, at most 200
	int m_history_position = -1;                        ///< Index in @ref m_history being shown, or -1 when editing a fresh line
	std::string m_draft;                                ///< The unfinished line saved when Up first enters the history
	std::vector<std::pair<bool, std::string>> m_log;    ///< Last 8 results
	std::vector<std::string> m_pin_lines;               ///< Last formatted pins
	std::chrono::steady_clock::time_point m_last_pin_update;    ///< When updatePins() last refreshed
	bool m_cycling = false;                                     ///< True between Tab presses that cycle through entries
	Completion m_cycle;                                         ///< The suggestions frozen when cycling started
	std::string m_cycle_text;                                   ///< The line as it was when cycling started
	usize m_cycle_index = 0;                                    ///< Entry currently inserted while cycling
	std::chrono::steady_clock::time_point m_last_message;       ///< When the last command ran, for View::message_age
	bool m_has_message = false;                                 ///< Whether any command has run
	std::set<int> m_held;                                       ///< Keys whose press we swallowed, so we swallow their release too
	event::Listener m_listener;                                 ///< Window input subscriptions
	bool m_attached = false;                                    ///< Whether attach() has subscribed
};

}

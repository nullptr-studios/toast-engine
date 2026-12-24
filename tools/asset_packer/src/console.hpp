/**
 * @file console.hpp
 * @author Xein
 * @date 4 Nov 2026
 * @brief Terminal helpers shared by packer, unpacker and pack_viewer: UTF-8 output and a one-line progress bar
 * @ingroup api_tool_packer
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <format>
#include <iostream>
#include <string>
#include <toast/types.hpp>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/ioctl.h>
#include <unistd.h>
#endif

/**
 * @brief Console output for the pack tools
 * @ingroup api_tool_packer
 */
namespace console {

/**
 * @brief Switches the Windows console to UTF-8 and turns on ANSI escape codes
 *
 * Without it the `→` and tree characters come out as garbage and the
 * progress bar's escape codes print literally. Does nothing on other
 * platforms, where terminals already handle both.
 */
inline void initUtf8() {
#ifdef _WIN32
	SetConsoleOutputCP(CP_UTF8);
	HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
	DWORD mode = 0;
	if (GetConsoleMode(out, &mode)) {
		SetConsoleMode(out, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
	}
#endif
}

/**
 * @brief Width of the terminal window in columns
 * @return The visible width, or 80 when stdout isn't a terminal
 */
inline auto width() -> usize {
#ifdef _WIN32
	CONSOLE_SCREEN_BUFFER_INFO info;
	if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info)) {
		return static_cast<usize>(info.srWindow.Right - info.srWindow.Left + 1);
	}
#else
	winsize ws {};
	if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) {
		return ws.ws_col;
	}
#endif
	return 80;
}

/**
 * @brief A `[=====>----] 3/10 path` bar redrawn in place on one line
 *
 * Hides the cursor while it lives and shows it again in the destructor,
 * so an exception halfway through still leaves the terminal usable. The
 * reflection generator draws the same bar with Spectre.Console
 * (`ReflectionGenerator::BarColumn`).
 *
 * @code
 * console::Progress progress(files.size());
 * for (usize i = 0; i < files.size(); ++i) {
 *     progress.update(i + 1, files[i]);
 * }
 * progress.finish();
 * @endcode
 */
class Progress {
public:
	/**
	 * @brief Hides the cursor and remembers the total
	 * @param total  Value of @p done that means finished
	 */
	explicit Progress(usize total) : m_total(total) { std::cout << "\x1b[?25l"; }

	~Progress() { std::cout << "\x1b[?25h" << std::flush; }

	Progress(const Progress&) = delete;
	auto operator=(const Progress&) -> Progress& = delete;

	/**
	 * @brief Redraws the bar
	 *
	 * The bar is at most 40 columns. The message gets whatever's left of the
	 * line and loses its start (not its end) when it doesn't fit, so the file
	 * name in a long path stays visible. The cut never splits a UTF-8 sequence.
	 *
	 * @param done     Items finished so far
	 * @param message  Text after the counter, usually the current path
	 */
	void update(usize done, const std::string& message) {
		const usize cols = std::max<usize>(width(), 20) - 1;
		const std::string counter = std::format(" {}/{} ", done, m_total);

		const usize fixed = 2 + counter.size();    // brackets + counter
		const usize bar_width = std::min<usize>(40, cols > fixed ? cols - fixed : 0);
		const usize filled = m_total == 0 ? 0 : bar_width * done / m_total;

		std::string bar;
		for (usize i = 0; i < bar_width; ++i) {
			if (i < filled) {
				bar += (i + 1 == filled && done < m_total) ? '>' : '=';
			} else {
				bar += '-';
			}
		}

		const usize used = 2 + bar_width + counter.size();
		std::string msg = message;
		const usize room = cols > used ? cols - used : 0;
		if (msg.size() > room) {
			msg = msg.substr(msg.size() - room);
			while (!msg.empty() && (static_cast<unsigned char>(msg.front()) & 0xC0) == 0x80) {
				msg.erase(msg.begin());
			}
		}

		std::cout << "\r\x1b[2K[\x1b[36m" << bar << "\x1b[0m]" << counter << msg << std::flush;
	}

	void finish() { std::cout << "\r\x1b[2K" << std::flush; }

private:
	usize m_total;
};

}

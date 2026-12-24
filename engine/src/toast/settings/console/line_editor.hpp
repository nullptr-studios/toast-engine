/**
 * @file line_editor.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief The console's single-line UTF-8 text buffer with a cursor
 * @ingroup api_console
 */

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/types.hpp>

namespace toast::console {

/**
 * @brief A UTF-8 line with a byte cursor that always sits on a character boundary
 *
 * There's no selection and no undo. Word motion treats spaces, tabs and
 * dots as separators, so Ctrl+Left in `time.scale` stops at `scale`.
 * Console drives it from key events; it does no locking of its own.
 */
class TOAST_API LineEditor {
public:
	/**
	 * @brief Inserts one character at the cursor
	 * @param codepoint  Unicode code point, control characters, DEL, surrogates and values past U+10FFFF are dropped
	 */
	void insert(u32 codepoint);

	/// @brief Inserts UTF-8 text at the cursor, one code point at a time, truncated sequences at the end are dropped
	/// @param utf8 The text
	void insert(std::string_view utf8);

	/// Deletes the character before the cursor
	void backspace();
	/// Deletes the character after the cursor
	void del();
	/// Moves one character left
	void left();
	/// Moves one character right
	void right();
	/// Moves to the start of the line
	void home();
	/// Moves to the end of the line
	void end();

	/// Moves to the start of the previous word
	void wordLeft();

	/// Moves to the end of the next word
	void wordRight();

	/**
	 * @brief Replaces the whole line and puts the cursor at the end
	 * @param text  New line
	 */
	void set(std::string text);

	/**
	 * @brief Replaces a byte range and puts the cursor after the inserted text
	 * @param begin  First byte; clamped to @p end
	 * @param end    One past the last byte; clamped to the line length
	 * @param text   Replacement
	 */
	void replace(usize begin, usize end, std::string_view text);

	/// @brief Returns the line
	/// @return The UTF-8 text
	[[nodiscard]]
	auto text() const -> const std::string& {
		return m_text;
	}

	/// @brief Returns the cursor
	/// @return Byte offset into text()
	[[nodiscard]]
	auto cursor() const -> usize {
		return m_cursor;
	}

private:
	std::string m_text;    ///< The line, UTF-8
	usize m_cursor = 0;    ///< Byte offset, always at a character start or the end
};

}

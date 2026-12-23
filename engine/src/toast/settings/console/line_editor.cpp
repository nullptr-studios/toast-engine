/**
 * @file line_editor.cpp
 * @ingroup api_console
 */

#include "line_editor.hpp"

#include <algorithm>

namespace toast::console {
namespace _detail {

/**
 * @brief Says whether a byte starts a UTF-8 character rather than continuing one
 * @param byte  The byte
 * @return False for 10xxxxxx bytes
 */
static auto startsCharacter(char byte) -> bool {
	return (static_cast<unsigned char>(byte) & 0xC0U) != 0x80U;
}

/**
 * @brief Word boundary characters for Ctrl+Left and Ctrl+Right
 * @param c  The character
 * @return True for space, tab and dot
 */
static auto isSeparator(char c) -> bool {
	return c == ' ' || c == '\t' || c == '.';
}

/**
 * @brief Appends the UTF-8 encoding of a code point
 * @param codepoint  The code point
 * @param out        Where to append
 * @return False, appending nothing, for control characters, DEL, surrogates and out-of-range values
 */
static auto encode(u32 codepoint, std::string& out) -> bool {
	if (codepoint < 0x20U || codepoint == 0x7FU || codepoint > 0x10FFFFU || (codepoint >= 0xD800U && codepoint <= 0xDFFFU)) {
		return false;
	}
	if (codepoint < 0x80U) {
		out += static_cast<char>(codepoint);
	} else if (codepoint < 0x800U) {
		out += static_cast<char>(0xC0U | (codepoint >> 6U));
		out += static_cast<char>(0x80U | (codepoint & 0x3FU));
	} else if (codepoint < 0x10000U) {
		out += static_cast<char>(0xE0U | (codepoint >> 12U));
		out += static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU));
		out += static_cast<char>(0x80U | (codepoint & 0x3FU));
	} else {
		out += static_cast<char>(0xF0U | (codepoint >> 18U));
		out += static_cast<char>(0x80U | ((codepoint >> 12U) & 0x3FU));
		out += static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU));
		out += static_cast<char>(0x80U | (codepoint & 0x3FU));
	}
	return true;
}

}

using namespace _detail;

void LineEditor::insert(u32 codepoint) {
	std::string encoded;
	if (encode(codepoint, encoded)) {
		m_text.insert(m_cursor, encoded);
		m_cursor += encoded.size();
	}
}

void LineEditor::insert(std::string_view utf8) {
	// Decode by hand and re-insert code point by code point, so pasted text
	// goes through the same filter as typed text (no tabs, no control characters)
	// A stray continuation byte is skipped on its own; a lead byte whose sequence runs off the end drops the tail
	for (usize i = 0; i < utf8.size();) {
		const auto lead = static_cast<unsigned char>(utf8[i]);
		size_t length = 1;
		if (lead >= 0xF0U) {
			length = 4;
		} else if (lead >= 0xE0U) {
			length = 3;
		} else if (lead >= 0xC0U) {
			length = 2;
		}
		if (lead < 0x80U) {
			insert(static_cast<u32>(lead));
		} else if (lead >= 0xC0U && i + length <= utf8.size()) {
			u32 codepoint = lead & (0xFFU >> (length + 1));
			for (usize k = 1; k < length; ++k) {
				codepoint = (codepoint << 6U) | (static_cast<unsigned char>(utf8[i + k]) & 0x3FU);
			}
			insert(codepoint);
		}
		i += length;
	}
}

void LineEditor::backspace() {
	if (m_cursor == 0) {
		return;
	}
	usize begin = m_cursor - 1;
	while (begin > 0 && !startsCharacter(m_text[begin])) {
		--begin;
	}
	m_text.erase(begin, m_cursor - begin);
	m_cursor = begin;
}

void LineEditor::del() {
	if (m_cursor >= m_text.size()) {
		return;
	}
	usize end = m_cursor + 1;
	while (end < m_text.size() && !startsCharacter(m_text[end])) {
		++end;
	}
	m_text.erase(m_cursor, end - m_cursor);
}

void LineEditor::left() {
	if (m_cursor == 0) {
		return;
	}
	--m_cursor;
	while (m_cursor > 0 && !startsCharacter(m_text[m_cursor])) {
		--m_cursor;
	}
}

void LineEditor::right() {
	if (m_cursor >= m_text.size()) {
		return;
	}
	++m_cursor;
	while (m_cursor < m_text.size() && !startsCharacter(m_text[m_cursor])) {
		++m_cursor;
	}
}

void LineEditor::home() {
	m_cursor = 0;
}

void LineEditor::end() {
	m_cursor = m_text.size();
}

void LineEditor::wordLeft() {
	while (m_cursor > 0 && isSeparator(m_text[m_cursor - 1])) {
		--m_cursor;
	}
	while (m_cursor > 0 && !isSeparator(m_text[m_cursor - 1])) {
		--m_cursor;
	}
}

void LineEditor::wordRight() {
	while (m_cursor < m_text.size() && isSeparator(m_text[m_cursor])) {
		++m_cursor;
	}
	while (m_cursor < m_text.size() && !isSeparator(m_text[m_cursor])) {
		++m_cursor;
	}
}

void LineEditor::set(std::string text) {
	m_text = std::move(text);
	m_cursor = m_text.size();
}

void LineEditor::replace(usize begin, usize end, std::string_view text) {
	end = std::min(end, m_text.size());
	begin = std::min(begin, end);
	m_text.replace(begin, end - begin, text);
	m_cursor = begin + text.size();
}

}

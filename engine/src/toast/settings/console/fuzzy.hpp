/**
 * @file fuzzy.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief The subsequence matcher behind every console completion
 * @ingroup api_console
 */

#pragma once

#include <algorithm>
#include <cctype>
#include <optional>
#include <string_view>
#include <toast/types.hpp>

namespace toast::console {

/**
 * @brief Scores how well @p pattern matches @p text as a case-insensitive subsequence
 *
 * `hre` matches `hot_reload` because h, r and e appear in that order. Each
 * matched character is worth 10. The first one earns 40 more at the start
 * of the text or 20 at a word start (after `_`, `.`, `-` or a space), minus
 * how far in it is (up to 10). Each later character earns 15 if it directly
 * follows the previous match, else loses the gap (up to 10) and gets 5 back
 * at a word start. So prefixes beat word-start matches, which beat scattered ones.
 *
 * @param pattern  What was typed, empty matches everything with score 0
 * @param text     Candidate
 * @return The score, or nothing if @p pattern isn't a subsequence of @p text
 */
inline auto fuzzyScore(std::string_view pattern, std::string_view text) -> std::optional<int> {
	if (pattern.empty()) {
		return 0;
	}

	// Greedy left-to-right scan
	// Each pattern character takes the first match after the previous one
	// Greedy can miss a better alignment later in the text, but it's linear and good enough for short names
	const auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
	const auto word_start = [&](usize index) {
		if (index == 0) {
			return true;
		}
		const char before = text[index - 1];
		return before == '_' || before == '.' || before == '-' || before == ' ';
	};

	int score = 0;
	usize position = 0;
	bool first = true;
	usize last = 0;
	for (const char wanted : pattern) {
		const char target = lower(wanted);
		while (position < text.size() && lower(text[position]) != target) {
			++position;
		}
		if (position >= text.size()) {
			return std::nullopt;
		}

		score += 10;
		if (first) {
			if (position == 0) {
				score += 40;
			} else if (word_start(position)) {
				score += 20;
			}
			score -= static_cast<int>(std::min<size_t>(position, 10));
		} else if (position == last + 1) {
			score += 15;
		} else {
			score -= static_cast<int>(std::min<usize>(position - last - 1, 10));
			score += word_start(position) ? 5 : 0;
		}
		first = false;
		last = position;
		++position;
	}
	return score;
}

}

/**
 * @file ranking.hpp
 * @author Xein
 * @date 25 Nov 2026
 * @brief Sorting completion entries by fuzzy score
 * @ingroup api_console
 */

#pragma once
#include "model.hpp"

#include <algorithm>
#include <vector>

namespace toast::console {

/// A completion entry and its fuzzyScore()
struct Scored {
	Entry entry;      ///< The entry
	int score = 0;    ///< Higher is a better match
};

/**
 * @brief Sorts best score first, then alphabetically by label, stable
 * @param scored  Entries to sort in place
 */
inline void rank(std::vector<Scored>& scored) {
	std::ranges::stable_sort(scored, [](const Scored& a, const Scored& b) {
		return a.score != b.score ? a.score > b.score : a.entry.label < b.entry.label;
	});
}

/**
 * @brief Ranks @p scored and moves the entries onto the end of @p out
 *
 * Called once per kind (variables, then subgroups, say), so each kind stays
 * together in the list and is ranked within itself
 *
 * @param out     Destination list
 * @param scored  Entries to rank and move; left with moved-from entries
 */
inline void append(std::vector<Entry>& out, std::vector<Scored>& scored) {
	rank(scored);
	for (auto& item : scored) {
		out.push_back(std::move(item.entry));
	}
}

}

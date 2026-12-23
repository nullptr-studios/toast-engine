/**
 * @file id.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @api TOAST_API
 * @brief Compile-time parameter ids and the FNV-1a hash behind them
 * @ingroup api_settings
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <toast/types.hpp>

namespace toast::params {

/**
 * @brief Hashes text with 64-bit FNV-1a
 *
 * Groups index their params by this hash, so GroupBase::find() costs one
 * hash and one map lookup. It's constexpr so string literals hash at compile
 * time through Id.
 *
 * @param text  Bytes to hash, no normalization: case and dots count
 * @return The 64-bit hash
 */
constexpr auto fnv1a(std::string_view text) noexcept -> u64 {
	u64 hash = 14695981039346656037ULL;
	for (const char c : text) {
		hash ^= static_cast<u8>(c);
		hash *= 1099511628211ULL;
	}
	return hash;
}

// clang-format off
/**
 * @brief Parameter id written as a string literal and hashed at compile time
 *
 * The constructor is `consteval` and only takes a literal, so you can't build
 * an Id from a runtime string. That's deliberate: ids are part of the file
 * format and should be visible in the source. Dots split an id into nested
 * TOML tables, so `"hot_reload.enabled"` is stored as `[hot_reload] enabled`.
 */
struct Id {
	std::string_view text;    ///< The literal, without its terminating zero, points into static storage
	u64 hash;                 ///< fnv1a() of #text

	/**
	 * @brief Takes a string literal and hashes it
	 * @tparam N  Size of the literal including the terminating zero
	 * @param literal  The id, e.g. `"fixed.rate"`
	 */
	template<usize N>
	consteval Id(const char (&literal)[N]) : text(literal, N - 1), hash(fnv1a(text)) { }
};
//clang-format on

}

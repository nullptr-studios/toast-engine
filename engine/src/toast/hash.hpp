/**
 * @file hash.hpp
 * @author Xein
 * @date 16 Oct 2026
 * @api TOAST_API
 * @brief Small constexpr hash helpers built on splitmix64
 *
 * These are for cache keys and change detection (did this mesh or this
 * parameter block change since last frame), not for anything that has to
 * resist an attacker.
 *
 * @ingroup api_util
 */

#pragma once

#include <bit>
#include <toast/types.hpp>

namespace toast {

/// 2^64 divided by the golden ratio; the increment splitmix64 is normally paired with
inline constexpr u64 k_golden_gamma = 0x9e3779b97f4a7c15ull;

/**
 * @brief Returns the splitmix64 finalizer of @p value
 *
 * A cheap, well-mixed 64-bit bijection: every input bit affects every output
 * bit. `UID::make()` uses the same mixer on the clock.
 *
 * @param value  Any 64-bit value
 * @return The mixed value
 */
[[nodiscard]]
constexpr auto splitmix64(u64 value) noexcept -> u64 {
	value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
	value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
	return value ^ (value >> 31);
}

/**
 * @brief Folds @p value into @p seed
 *
 * Order matters: combining a then b gives a different seed than b then a
 *
 * @param seed   Running hash, updated in place, start it at 0 or any constant
 * @param value  Value to mix in
 */
constexpr void hashCombine(u64& seed, u64 value) noexcept {
	seed = splitmix64(value + k_golden_gamma + seed);
}

/**
 * @brief Folds the bit patterns of @p count floats into @p seed
 *
 * It hashes bits, not values, so `0.0f` and `-0.0f` hash differently and
 * every NaN payload is its own value. That's what you want for "did this
 * data change", and wrong for "are these numbers equal".
 *
 * @param seed   Running hash, updated in place
 * @param data   First float, may be null when @p count is 0
 * @param count  Number of floats to read
 */
constexpr void hashFloats(u64& seed, const f32* data, usize count) noexcept {
	for (usize i = 0; i < count; ++i) {
		hashCombine(seed, std::bit_cast<u32>(data[i]));
	}
}

}

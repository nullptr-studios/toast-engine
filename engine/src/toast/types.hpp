/**
 * @file types.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @api TOAST_API
 * @brief Short integer and float aliases used everywhere in the engine
 * @ingroup api_util
 */

#pragma once

#include <cstddef>
#include <cstdint>

using i8 = std::int8_t;          ///< Signed 8-bit integer
using i16 = std::int16_t;        ///< Signed 16-bit integer
using i32 = std::int32_t;        ///< Signed 32-bit integer
using i64 = std::int64_t;        ///< Signed 64-bit integer

using u8 = std::uint8_t;         ///< Unsigned 8-bit integer
using u16 = std::uint16_t;       ///< Unsigned 16-bit integer
using u32 = std::uint32_t;       ///< Unsigned 32-bit integer
using u64 = std::uint64_t;       ///< Unsigned 64-bit integer

using usize = std::size_t;       ///< Sizes and indices
using isize = std::ptrdiff_t;    ///< Signed sizes and offsets

using f32 = float;               ///< 32-bit float
using f64 = double;              ///< 64-bit float

static_assert(sizeof(f32) == 4, "f32 must be 32 bits");
static_assert(sizeof(f64) == 8, "f64 must be 64 bits");

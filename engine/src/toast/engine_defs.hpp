/**
 * @file engine_defs.hpp
 * @author Dario
 * @date 06 Jul 2026
 * @api TOAST_API
 * @brief Compiler portability macros shared by C and C++ code
 * @ingroup api_util
 */

#pragma once

#ifdef __cplusplus
#if defined(_MSC_VER)
/**
 * @brief Asks the compiler to inline a function no matter what its heuristics say
 *
 * `__forceinline` on MSVC, `__attribute__((always_inline))` on GCC and Clang,
 * plain `inline` elsewhere and nothing at all when included from C. Keep it
 * for small hot functions; it doesn't make big ones faster.
 */
#define TOAST_FORCE_INLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define TOAST_FORCE_INLINE __attribute__((always_inline))
#else
#define TOAST_FORCE_INLINE inline
#endif
#else
#define TOAST_FORCE_INLINE
#endif

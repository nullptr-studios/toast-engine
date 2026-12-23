/**
 * @file export.h
 * @author Xein
 * @date 17 Feb 2026
 * @brief Export and `noexcept` macros for the plain C API headers
 * @ingroup api_ffi
 */

#pragma once

#if defined(_WIN32)
#if defined(TOAST_EXPORT)
/// Exports a C entry point from `toast_engine` (`dllexport` while building the engine)
#define TOAST_C_API __declspec(dllexport)
#else
/// Imports a C entry point from `toast_engine` (`dllimport` for everyone else)
#define TOAST_C_API __declspec(dllimport)
#endif
#elif defined(__GNUC__)
#define TOAST_C_API __attribute__((visibility("default")))
#else
#define TOAST_C_API
#endif

#if defined(__cplusplus)
/// `noexcept` in C++, nothing in C; no C API function lets a C++ exception escape
#define NOEXCEPT noexcept
#else
/// `noexcept` in C++, nothing in C
#define NOEXCEPT
#endif

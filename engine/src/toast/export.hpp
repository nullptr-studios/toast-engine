/**
 * @file export.hpp
 * @author Xein
 * @date 05 Apr 26
 * @brief The `TOAST_API` export macro for symbols that live in `toast_engine`
 * @ingroup api_util
 */

#pragma once

/**
 * @def TOAST_API
 * @brief Marks a class or function as part of the engine library's public ABI
 *
 * The engine build defines `TOAST_EXPORT`, so on Windows this is
 * `__declspec(dllexport)` there and `__declspec(dllimport)` in extensions. On
 * GCC and Clang it sets default visibility. Extensions don't use it for their
 * own symbols; they have `TOAST_EXTENSION_EXPORT` for that.
 */
#if defined(_WIN32)
#if defined(TOAST_EXPORT)
#define TOAST_API __declspec(dllexport)
#else
#define TOAST_API __declspec(dllimport)
#endif
#elif defined(__GNUC__)
#define TOAST_API __attribute__((visibility("default")))
#else
#define TOAST_API
#endif

/**
 * @file log.h
 * @author Xein
 * @date 19 Mar 2026
 * @brief C logging entry points, so the C# editor and player log into the same stream as the engine
 *
 * Every record goes through the same logger as `TOAST_INFO` and friends,
 * with a native backtrace captured at the call. Unlike the C++ macros,
 * toast_critical() doesn't abort and nothing here breaks into a debugger.
 * None of the pointers are kept after the call returns.
 *
 * @ingroup api_ffi
 * @see @ref manual_logging, @ref tools_log_server
 */

#pragma once
#include "export.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Logs at trace level
 * @param sink         Category shown in the log viewer; anything up to the last `:` is dropped
 * @param message      The message
 * @param file_name    Source file to show (the C# side passes its caller file)
 * @param line_number  Source line
 */
TOAST_C_API void toast_trace(const char* sink, const char* message, const char* file_name, unsigned line_number) NOEXCEPT;
/**
 * @brief Logs at trace level with an extra details block (shown expanded in the viewer)
 * @param sink         Category
 * @param message      One-line message
 * @param details      Longer text, or null
 * @param file_name    Source file
 * @param line_number  Source line
 */
TOAST_C_API void toast_trace_details(
    const char* sink, const char* message, const char* details, const char* file_name, unsigned line_number
) NOEXCEPT;
/**
 * @brief Logs at info level
 * @param sink         Category
 * @param message      The message
 * @param file_name    Source file
 * @param line_number  Source line
 */
TOAST_C_API void toast_info(const char* sink, const char* message, const char* file_name, unsigned line_number) NOEXCEPT;
/**
 * @brief Logs at warning level
 * @param sink         Category
 * @param message      The message
 * @param file_name    Source file
 * @param line_number  Source line
 */
TOAST_C_API void toast_warn(const char* sink, const char* message, const char* file_name, unsigned line_number) NOEXCEPT;
/**
 * @brief Logs at error level and flushes to the log server before returning (up to 500 ms)
 * @param sink         Category
 * @param message      The message
 * @param file_name    Source file
 * @param line_number  Source line
 */
TOAST_C_API void toast_error(const char* sink, const char* message, const char* file_name, unsigned line_number) NOEXCEPT;
/**
 * @brief Logs at critical level and flushes, doesn't abort; that's up to the caller
 * @param sink         Category
 * @param message      The message
 * @param file_name    Source file
 * @param line_number  Source line
 */
TOAST_C_API void toast_critical(const char* sink, const char* message, const char* file_name, unsigned line_number) NOEXCEPT;
/**
 * @brief Forgets cached backtrace symbols
 *
 * Call it after libraries were unloaded or rebuilt (an extension hot reload),
 * otherwise old addresses resolve to stale names. On Windows it also unloads
 * the PDBs dbghelp loaded, so the rebuilt ones can be written.
 */
TOAST_C_API void toast_log_invalidate_backtraces(void) NOEXCEPT;

#ifdef __cplusplus
}
#endif

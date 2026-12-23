/**
 * @file text.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief The one-line text form of a Value, shared by the console, the editor and the FFI
 * @ingroup api_settings
 */

#pragma once
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/settings/value.hpp>

namespace toast::params {

/**
 * @brief Parses what a person typed into a Value
 *
 * | Type      | Accepted text                                                                 |
 * |-----------|-------------------------------------------------------------------------------|
 * | boolean   | `true`, `false`, `on`, `off` (lowercase only)                                  |
 * | integer   | a whole number, or with @p options one of the names (any case) or its index    |
 * | floating  | a finite number                                                               |
 * | string    | the text as is, or `"quoted"` with backslash escapes for quote and backslash   |
 * | vec2/3/4  | 2, 3 or 4 numbers separated by spaces                                         |
 * | quat      | 4 numbers, x y z w                                                            |
 * | asset     | a URI containing `://`, quoted if it has spaces, or empty for none           |
 *
 * Lists separate elements with `;` (outside quotes). An empty or all-space
 * text is an empty list; an empty element is an error.
 *
 * @param text      What was typed, leading and trailing spaces are trimmed
 * @param type      The param's Type
 * @param is_array  True for list params
 * @param options   Names for integer values, from Meta::options
 * @return The value, or a short message like `expected 3 numbers, got 2` or `element 2: expected a number, got 'x'`
 * @see toText()
 */
TOAST_API auto fromText(std::string_view text, Type type, bool is_array, std::span<const std::string_view> options = {})
    -> std::expected<Value, std::string>;

/**
 * @brief Formats a Value so fromText() reads it back unchanged
 *
 * Strings come out quoted, integers with options come out as their name,
 * and floats use the shortest form that round-trips (as `f32` when the value
 * fits one, so 0.1 prints as `0.1`).
 *
 * @param value    The value
 * @param type     The param's Type; only used to decide whether @p options apply
 * @param options  Names for integer values
 * @return The text, lists are joined with `;`
 */
TOAST_API auto toText(const Value& value, Type type, std::span<const std::string_view> options = {}) -> std::string;

}

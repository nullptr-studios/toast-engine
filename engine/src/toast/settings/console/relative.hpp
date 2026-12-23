/**
 * @file relative.hpp
 * @author Xein
 * @date 25 Nov 2026
 * @brief Relative values in the console: `~` for "what it is now", `~+1`, `~*2`, `!~`
 * @ingroup api_console
 */

#pragma once
#include <expected>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/settings/value.hpp>

namespace toast::console {

/**
 * @brief Says whether typed text uses `~` outside quotes
 * @param text  The value part of a console line
 * @return True if resolveRelative() has work to do
 */
[[nodiscard]]
TOAST_API auto hasRelative(std::string_view text) -> bool;

/**
 * @brief Rewrites a relative value into an absolute one, as text
 *
 * | Typed         | Means                                           | Types               |
 * |---------------|-------------------------------------------------|---------------------|
 * | `~`           | the current value                               | all but quaternions |
 * | `!~`          | the opposite of the current value               | booleans            |
 * | `~+n` `~-n` `~*n` `~/n` | current value plus, minus, times, divided by n | numbers and vectors |
 * | `~+1 ~ 0`     | one token per component, mixing forms           | vectors             |
 *
 * A single token on a vector applies to every component, so `~*2` doubles
 * all of them. Integer results are truncated toward zero. Integer params
 * with option names don't work here: the current text is a name, not a
 * number, so you get "'fast' is not a number to start from".
 *
 * @param typed    What was typed after the path
 * @param current  The current value in toText() form
 * @param type     The target's Type
 * @return The absolute text, ready for params::fromText(), or a message
 */
[[nodiscard]]
TOAST_API auto resolveRelative(std::string_view typed, std::string_view current, toast::params::Type type)
    -> std::expected<std::string, std::string>;

}

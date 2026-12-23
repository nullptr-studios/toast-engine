/**
 * @file palette.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief The console's color palette, for whoever draws it
 *
 * Nothing in the engine reads these; the console is drawn by a renderer
 * extension, which may use them or not. The ImGui console pass in mafia-voxels
 * currently hard-codes its own grays instead.
 *
 * @ingroup api_console
 */

#pragma once

#include <cstdint>
#include <toast/types.hpp>

namespace toast::console::palette {

/// An 8-bit sRGB color without alpha
struct Color {
	u8 r;                                                    ///< Red
	u8 g;                                                    ///< Green
	u8 b;                                                    ///< Blue
};

inline constexpr Color k_bg1 {0x12, 0x11, 0x11};           ///< Darkest background
inline constexpr Color k_bg2 {0x1F, 0x1D, 0x1E};           ///< Background, one step up
inline constexpr Color k_bg3 {0x2B, 0x2A, 0x2A};           ///< Background, two steps up
inline constexpr Color k_bg4 {0x38, 0x36, 0x37};           ///< Background, three steps up
inline constexpr Color k_bg5 {0x45, 0x43, 0x43};           ///< Lightest background

inline constexpr Color k_text {0xFA, 0xFA, 0xFA};          ///< Main text, near white
inline constexpr Color k_text_muted {0xA0, 0xA0, 0xA0};    ///< Secondary text, mid gray

inline constexpr Color k_red {0xFF, 0x16, 0x59};           ///< Red accent
inline constexpr Color k_green {0x00, 0xFF, 0x40};         ///< Green accent
inline constexpr Color k_blue {0x29, 0xAD, 0xFF};          ///< Blue accent
inline constexpr Color k_magenta {0xAD, 0x73, 0xFF};       ///< Magenta accent
inline constexpr Color k_orange {0xFF, 0xA3, 0x00};        ///< Orange accent
inline constexpr Color k_cyan {0x73, 0xFF, 0xEA};          ///< Cyan accent

}

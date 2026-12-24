/**
 * @file game_extension.cpp
 * @brief Make a game: Tetris. The game's extension class.
 *
 * tetris::Board registers itself through reflection, so there's nothing to do
 * here but say hello. The rules live in Lua (assets/scripts/game.lua), the
 * controls in assets/scripts/controls.lua.
 */

#include <toast/extensions/extension.hpp>
#include <toast/log.hpp>

namespace tetris {

namespace _detail {

class Game : public toast::Extension {
public:
	void init(toast::ExtensionContext& ctx) override { TOAST_INFO("Game", "{} is starting", ctx.manifest().name); }
};

}

using namespace _detail;

}

TOAST_EXTENSION(tetris::Game)

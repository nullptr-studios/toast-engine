/**
 * @file game_extension.cpp
 * @brief Make a game: Pong. The game's extension class.
 *
 * pong::Ball registers itself through reflection, so there's nothing to do here
 * but say hello. The rules live in Lua (assets/scripts/match.lua).
 */

#include <toast/extensions/extension.hpp>
#include <toast/log.hpp>

namespace pong {

namespace _detail {

class Game : public toast::Extension {
public:
	void init(toast::ExtensionContext& ctx) override { TOAST_INFO("Game", "{} is starting", ctx.manifest().name); }
};

}

using namespace _detail;

}

TOAST_EXTENSION(pong::Game)

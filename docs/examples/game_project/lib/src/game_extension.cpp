/**
 * @file game_extension.cpp
 *
 * @brief The entry point of the game: the one object the engine creates when it loads the extension.
 * Nodes and assets of the game register themselves, add them under src/ as [[ToastNode]] classes.
 */

#include <toast/extensions/extension.hpp>
#include <toast/log.hpp>

namespace sentries {

namespace _detail {

class Game : public toast::Extension {
public:
	void init(toast::ExtensionContext& ctx) override { TOAST_INFO("Game", "{} is starting", ctx.manifest().name); }
};

}

using namespace _detail;

}

TOAST_EXTENSION(sentries::Game)

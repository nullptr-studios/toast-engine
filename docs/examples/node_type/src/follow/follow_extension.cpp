// Tutorial 4: a new node type. See docs/pages/tutorials/node-type.md.
// The node registers itself through reflection; the extension has nothing else to do.

#include <toast/extensions/extension.hpp>

namespace follow {

class FollowExtension : public toast::Extension { };

}

TOAST_EXTENSION(follow::FollowExtension)

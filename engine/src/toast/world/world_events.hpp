/**
 * @file world_events.hpp
 * @author Xein
 * @date 18 May 2026
 * @api TOAST_API
 * @brief Events sent or received by the World (load, root swap, cache, destroy, attach)
 * @ingroup api_world
 *
 * World isn't exported from the engine library, so these are how extensions, Lua and the editor move trees around.
 * They're queued with `event::send<T>(...)` from any thread and handled on the main thread at the next
 * `event::pollEvents()`, which the engine runs near the start of the frame, before owners tick.
 *
 * @warning The node events carry a raw `Node*`. If the node is destroyed between send and delivery, the handler
 * dereferences a dangling pointer. Only send them for nodes you know survive until the next frame starts.
 *
 * @see @ref manual_events
 */

#pragma once
#include "box.hpp"

#include <string>
#include <toast/events/event.hpp>
#include <toast/uid.hpp>

namespace toast {
class Node;
}

namespace event {

/**
 * @brief Loads a prefab asynchronously as a new tree; see toast::World::loadNode()
 *
 * @code
 * event::send<event::LoadNode>(level_uid);
 * @endcode
 */
struct LoadNode : Event<LoadNode> {
	/**
	 * @param uid The prefab asset
	 */
	explicit LoadNode(toast::UID uid) : uid(uid) { }

	toast::UID uid;    ///< The prefab asset
};

/// Loads a prefab by asset URI; a URI that doesn't resolve logs a warning
struct LoadNodeByURI : Event<LoadNodeByURI> {
	/**
	 * @param uri Asset URI
	 */
	explicit LoadNodeByURI(std::string uri) : uri(std::move(uri)) { }

	std::string uri;    ///< Asset URI of the prefab
};

/// Makes a cached or global tree the scene root; see toast::World::setRoot()
struct SetWorldRoot : Event<SetWorldRoot> {
	/**
	 * @param node Root of a cached or global tree
	 */
	explicit SetWorldRoot(toast::Node& node) : node(&node) { }

	toast::Node* node;    ///< The new root
};

/// Parks a tree in the cache, running onDisable and end; see toast::World::cacheNode()
struct CacheNode : Event<CacheNode> {
	/**
	 * @param node The node to cache
	 */
	explicit CacheNode(toast::Node& node) : node(&node) { }

	toast::Node* node;    ///< The node to cache
};

/// Destroys a cached tree, see toast::World::destroyNode(), anything not in the cache is refused with a warning
struct DestroyNode : Event<DestroyNode> {
	/**
	 * @brief Requests destruction
	 * @param node Root of a cached tree
	 */
	explicit DestroyNode(toast::Node& node) : node(&node) { }

	toast::Node* node;    ///< Root of the cached tree
};

/// Moves a cached tree into the global list and starts it
struct MakeNodeGlobal : Event<MakeNodeGlobal> {
	/**
	 * @brief Requests the move
	 * @param node Root of a cached tree
	 */
	explicit MakeNodeGlobal(toast::Node& node) : node(&node) { }

	toast::Node* node;    ///< Root of the cached tree
};

/// Reparents a node under a node of the scene, starting it if it came from the cache
struct AttachNode : Event<AttachNode> {
	/**
	 * @param node   The node to move
	 * @param parent The new parent, must be in the scene
	 */
	explicit AttachNode(toast::Node& node, toast::Node& parent) : node(&node), parent(&parent) { }

	toast::Node* node;      ///< The node to move
	toast::Node* parent;    ///< The new parent
};

/// Sent by the World when the scene root was replaced by another tree
struct SceneChanged : Event<SceneChanged> { };

/// Sent when nodes were created or spawned under a live tree, or the root changed, listen to it to refresh tree views
struct HierarchyChanged : Event<HierarchyChanged> { };

}

/**
 * @file application.hpp
 * @author Xein
 * @date 10 Feb 2026
 * @brief Application layers: per-frame hooks that live outside the node tree
 * @ingroup api_core
 */

#pragma once

#include <memory>
#include <string_view>
#include <toast/export.hpp>
#include <toast/types.hpp>

namespace toast {

/**
 * @brief A piece of per-frame code that isn't a node
 *
 * Layers sit on a single stack owned by the engine. Every frame, after the
 * extensions' own `tick()`, the engine calls tick() on each layer from the
 * bottom of the stack to the top. fixedTick() runs inside the fixed-step loop,
 * after the node owners and extensions have taken their fixed step.
 *
 * A layer remembers which module pushed it. When that module (an extension) is
 * unloaded the engine pops the layer for you, before anything else of the
 * module goes away, so you don't need an `onUnload` hook just for this.
 *
 * Everything here runs on the main thread.
 *
 * @code
 * class FrameCounter : public toast::ApplicationLayer {
 * public:
 *     void tick() override { ++m_frames; }
 *     auto name() const -> std::string_view override { return "frame counter"; }
 * private:
 *     u64 m_frames = 0;
 * };
 *
 * auto* counter = toast::pushLayer<FrameCounter>();
 * // ...
 * toast::popLayer(counter);
 * @endcode
 *
 * @mainthread
 * @see @ref manual_application
 */
class TOAST_API ApplicationLayer {
public:
	virtual ~ApplicationLayer() = default;

	/// Called once, right after the layer lands on the stack
	virtual void onPush() { }

	/// Called once per engine frame, after the extensions' `tick()`
	virtual void tick() { }

	/// Called once per fixed step (60 Hz by default, see TimeParams), after nodes and extensions
	virtual void fixedTick() { }

	/// Called once when the layer leaves the stack
	virtual void onPop() { }

	/**
	 * @brief Returns a name for trace logs
	 * @return `"layer"` unless you override it
	 */
	[[nodiscard]]
	virtual auto name() const -> std::string_view {
		return "layer";
	}
};

/**
 * @brief Puts @p layer on top of the stack and calls its `onPush()`
 *
 * The stack takes ownership. The layer is tagged with currentModule(), so it's
 * popped automatically when that module unloads.
 *
 * @param layer  The layer to own
 * @return A raw pointer you can later pass to popLayer(), it stays valid until
 *         the layer is popped
 * @mainthread
 */
TOAST_API auto pushLayer(std::unique_ptr<ApplicationLayer> layer) -> ApplicationLayer*;

/**
 * @brief Removes @p layer from the stack, calls its `onPop()` and destroys it
 *
 * Popping a pointer that isn't on the stack logs a warning and does nothing
 *
 * @param layer  A pointer returned by pushLayer()
 * @mainthread
 */
TOAST_API void popLayer(ApplicationLayer* layer);

/**
 * @brief Constructs a @p T in place and pushes it
 *
 * @tparam T     An ApplicationLayer subclass
 * @tparam Args  Constructor argument types
 * @param args   Forwarded to T's constructor
 * @return The new layer, typed as T, owned by the stack
 * @mainthread
 */
template<typename T, typename... Args>
auto pushLayer(Args&&... args) -> T* {
	return static_cast<T*>(pushLayer(std::make_unique<T>(std::forward<Args>(args)...)));
}

}

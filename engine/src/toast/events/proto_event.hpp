/**
 * @file proto_event.hpp
 * @author Xein
 * @date 15 Jun 2026
 * @brief Exposing a C++ event to the editor (and any other C host) as a protobuf message
 *
 * The editor is a C# process that can't see C++ types. To let it send or
 * receive an event, you describe the event once as a `.proto` message,
 * specialize ProtoTraits to convert between the two, and put
 * TOAST_PROTO_EVENT() in a .cpp file. From then on the C API in
 * `toast/ffi/events.h` can find the event by the message's full protobuf
 * name (for example `proto.events.SignalState`):
 *
 * - `events_send(name, bytes, size)` parses the bytes and calls
 *   event::send<T>(), so the event goes through the normal queue.
 * - `events_listener_subscribe(handle, name, callback, user_data, priority)`
 *   subscribes a C++ Listener whose callback serializes each event and hands
 *   the bytes to `callback`. A non-zero return consumes the event.
 *
 * On the C# side `editor.Engine.Events.Send()` and `editor.Engine.Listener`
 * wrap these, using the C# classes `protoc` generates from the same file.
 *
 * @ingroup api_events
 * @see @ref manual_events, @ref arch_ffi
 */

#pragma once

#include <concepts>
#include <exception>
#include <string>
#include <toast/events/event.hpp>
#include <toast/events/listener.hpp>
#include <toast/log.hpp>
#include <toast/module.hpp>

namespace event {

/**
 * @brief C callback that receives a serialized event
 *
 * Same shape as `event_callback` in `toast/ffi/events.h`. `name` is the full
 * protobuf message name; `data` and `size` are the serialized message and are
 * only valid during the call. Return non-zero to consume the event. Called on
 * the main thread during event::pollEvents().
 */
using ProtoCallback = int (*)(const char* name, const u8* data, u32 size, void* user_data) noexcept;

/**
 * @brief Conversion between an event and its protobuf message, specialize it for each exposed event
 *
 * A specialization needs two type aliases and two static functions:
 *
 * @code
 * // game_events.proto: package game; message ScoreChanged { int32 score = 1; }
 * #include "game_events.pb.h"
 * #include <toast/events/proto_event.hpp>
 *
 * template<>
 * struct event::ProtoTraits<ScoreChanged> {
 *     using Proto = game::ScoreChanged;
 *     using Event = ScoreChanged;
 *
 *     static auto toProto(const Event& e) -> Proto {
 *         Proto p;
 *         p.set_score(e.score);
 *         return p;
 *     }
 *
 *     static auto fromProto(const Proto& p) -> Event { return Event {p.score()}; }
 * };
 *
 * TOAST_PROTO_EVENT(ScoreChanged);
 * @endcode
 *
 * @tparam T The event type
 */
template<typename T>
struct ProtoTraits;

/**
 * @brief An event type with a complete ProtoTraits specialization
 * @tparam T Event type
 */
template<typename T>
concept ExposedEvent = requires(const T& e, const typename ProtoTraits<T>::Proto& p) {
	typename ProtoTraits<T>::Proto;
	typename ProtoTraits<T>::Event;
	{ ProtoTraits<T>::toProto(e) } -> std::same_as<typename ProtoTraits<T>::Proto>;
	{ ProtoTraits<T>::fromProto(p) } -> std::same_as<typename ProtoTraits<T>::Event>;
};

namespace _detail {

/// The three operations the C API needs for one exposed event, with the type erased
struct ProtoEntry {
	i32 (*send)(const u8* data, u32 size);    ///< Parses and queues, returns 0 on success and -2 if the bytes don't parse
	void (*subscribe)(
	    Listener&, ProtoCallback, void* user_data, i8 priority, const char* label
	);                                        ///< Subscribes a serializing callback on the listener under `label`
	void (*unsubscribe)(Listener&, const char* label);    ///< Removes every subscription with `label` on the listener
};

/**
 * @brief Adds or replaces the entry for a protobuf message name
 *
 * The first call also hooks module unload, so entries registered by an
 * extension disappear when that extension is unloaded.
 *
 * @param name   Full protobuf message name
 * @param entry  Functions from makeProtoEntry()
 * @param module Module that owns the code in `entry`
 * @threadsafe
 */
TOAST_API void registerProtoEntry(std::string name, ProtoEntry entry, toast::ModuleId module);

/**
 * @brief Builds the ProtoEntry for one exposed event
 *
 * The subscribe function catches exceptions from serialization and logs a
 * warning, so one bad event can't stop the rest of the callbacks.
 *
 * @tparam T Event type with a ProtoTraits specialization
 * @return Function pointers that live in the calling module
 */
template<ExposedEvent T>
auto makeProtoEntry() -> ProtoEntry {
	using Traits = ProtoTraits<T>;
	using Proto = typename Traits::Proto;

	return {
	  .send = [](const u8* data, u32 size) -> i32 {
		  Proto p;
		  if (not p.ParseFromArray(data, static_cast<int>(size))) {
			  return -2;
		  }
		  event::send<T>(Traits::fromProto(p));
		  return 0;
	  },
	  .subscribe =
	      [](Listener& l, ProtoCallback callback, void* user_data, i8 priority, const char* label) {
		      l.subscribe<T>(
		          std::string {label},
		          [callback, user_data](T& ev) -> bool {
			          try {
				          const Proto p = Traits::toProto(ev);
				          const std::string bytes = p.SerializeAsString();
				          const std::string name {Proto::default_instance().GetTypeName()};
				          return callback(
				                     name.c_str(), reinterpret_cast<const u8*>(bytes.data()), static_cast<u32>(bytes.size()), user_data
				                 ) != 0;
			          } catch (const std::exception& e) {
				          // one bad event must not kill the whole chain
				          TOAST_WARN("Events", "Failed to serialize event {}: {}", Proto::default_instance().GetTypeName(), e.what());
				          return false;
			          }
		          },
		          priority
		      );
	      },
	  .unsubscribe = [](Listener& l, const char* label) { l.unsubscribe<T>(std::string_view {label}); },
	};
}

/**
 * @brief Static-init helper behind TOAST_PROTO_EVENT(): registers `T` when its module loads
 * @tparam T Event type with a ProtoTraits specialization
 */
template<ExposedEvent T>
struct ProtoAutoRegister {
	/// Registers `T` under its message name, owned by the module that is loading
	ProtoAutoRegister() {
		registerProtoEntry(
		    std::string {ProtoTraits<T>::Proto::default_instance().GetTypeName()}, makeProtoEntry<T>(), toast::currentModule()
		);
	}
};

}

}

/// Token paste used by TOAST_PROTO_CAT()
#define TOAST_PROTO_CAT_IMPL(a, b) a##b
/// Pastes two tokens after expanding them, so `__LINE__` becomes a number
#define TOAST_PROTO_CAT(a, b) TOAST_PROTO_CAT_IMPL(a, b)

/**
 * @brief Makes an event reachable from the C API under its protobuf message name
 *
 * Put it at namespace scope in one .cpp file, after the ProtoTraits
 * specialization. It defines a static object whose constructor registers the
 * event when the module loads. Two uses on the same line of the same file
 * collide, so give each its own line.
 *
 * @param EventType Event type with a ProtoTraits specialization
 * @see event::ProtoTraits
 */
#define TOAST_PROTO_EVENT(EventType)                                                                      \
	static const ::event::_detail::ProtoAutoRegister<EventType> TOAST_PROTO_CAT(_proto_auto_, __LINE__) { }

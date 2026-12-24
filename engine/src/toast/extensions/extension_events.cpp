/**
 * @file extension_events.cpp
 * @ingroup api_extensions
 */

#include "extension_events.pb.h"

#include <toast/events/proto_event.hpp>
#include <toast/extensions/extension_events.hpp>

namespace event {

/// Conversion between this event and the `proto.events` message of the same name
template<>
struct ProtoTraits<ExtensionUpdateAvailable> {
	/// Message generated from extension_events.proto
	using Proto = proto::events::ExtensionUpdateAvailable;
	/// The C++ event
	using Event = ExtensionUpdateAvailable;

	/**
	 * @param e Event to convert
	 * @return The message
	 */
	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_id(e.id);
		p.set_name(e.name);
		p.set_current(e.current);
		p.set_latest(e.latest);
		p.set_version(e.version);
		return p;
	}

	/**
	 * @param p Parsed message
	 * @return The event
	 */
	static auto fromProto(const Proto& p) -> Event { return Event {p.id(), p.name(), p.current(), p.latest(), p.version()}; }
};

/// Makes the event above reachable from the C API under its message name
TOAST_PROTO_EVENT(ExtensionUpdateAvailable);

/// Conversion between this event and the `proto.events` message of the same name
template<>
struct ProtoTraits<ExtensionReloadProgress> {
	/// Message generated from extension_events.proto
	using Proto = proto::events::ExtensionReloadProgress;
	/// The C++ event
	using Event = ExtensionReloadProgress;

	/**
	 * @param e Event to convert
	 * @return The message
	 */
	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_extension(e.extension);
		p.set_stage(static_cast<i32>(e.stage));
		p.set_fraction(e.fraction);
		p.set_message(e.message);
		return p;
	}

	/**
	 * @param p Parsed message
	 * @return The event
	 */
	static auto fromProto(const Proto& p) -> Event {
		return Event {p.extension(), static_cast<Event::Stage>(p.stage()), p.fraction(), p.message()};
	}
};

/// Makes the event above reachable from the C API under its message name
TOAST_PROTO_EVENT(ExtensionReloadProgress);

/// Conversion between this event and the `proto.events` message of the same name
template<>
struct ProtoTraits<MissingNodeTypes> {
	/// Message generated from extension_events.proto
	using Proto = proto::events::MissingNodeTypes;
	/// The C++ event
	using Event = MissingNodeTypes;

	/**
	 * @param e Event to convert
	 * @return The message
	 */
	static auto toProto(const Event& e) -> Proto {
		Proto p;
		for (const auto& missing : e.missing) {
			auto* entry = p.add_missing();
			entry->set_type(missing.type);
			entry->set_extension(missing.extension);
			entry->set_count(missing.count);
		}
		return p;
	}

	/**
	 * @param p Parsed message
	 * @return The event
	 */
	static auto fromProto(const Proto& p) -> Event {
		std::vector<Event::Missing> missing;
		for (const auto& entry : p.missing()) {
			missing.push_back({entry.type(), entry.extension(), entry.count()});
		}
		return Event {std::move(missing)};
	}
};

/// Makes the event above reachable from the C API under its message name
TOAST_PROTO_EVENT(MissingNodeTypes);

/// Conversion between this event and the `proto.events` message of the same name
template<>
struct ProtoTraits<ExtensionsChanged> {
	/// Message generated from extension_events.proto
	using Proto = proto::events::ExtensionsChanged;
	/// The C++ event
	using Event = ExtensionsChanged;

	/// @return An empty message; the event has no fields
	static auto toProto(const Event&) -> Proto { return {}; }

	/// @return A default event
	static auto fromProto(const Proto&) -> Event { return {}; }
};

/// Makes the event above reachable from the C API under its message name
TOAST_PROTO_EVENT(ExtensionsChanged);

/// Conversion between this event and the `proto.events` message of the same name
template<>
struct ProtoTraits<StartupProgress> {
	/// Message generated from extension_events.proto
	using Proto = proto::events::StartupProgress;
	/// The C++ event
	using Event = StartupProgress;

	/**
	 * @param e Event to convert
	 * @return The message
	 */
	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_title(e.title);
		p.set_finished(e.finished);
		p.set_total(e.total);
		for (const auto& name : e.active) {
			p.add_active(name);
		}
		p.set_ended(e.ended);
		return p;
	}

	/**
	 * @param p Parsed message
	 * @return The event
	 */
	static auto fromProto(const Proto& p) -> Event {
		return Event {
		  p.title(), p.finished(), p.total(), {p.active().begin(), p.active().end()},
         p.ended()
		};
	}
};

/// Makes the event above reachable from the C API under its message name
TOAST_PROTO_EVENT(StartupProgress);

}

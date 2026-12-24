/**
 * @file signals_events.cpp
 * @ingroup api_signals
 */

#include "signals.pb.h"

#include <toast/events/proto_event.hpp>
#include <toast/events/signals_events.hpp>

namespace event {

/**
 * @brief Maps a connection source to the proto enum, the numeric values line up, so it's a cast
 * @param source C++ value
 * @return Proto value
 */
static auto toProtoSource(signals::ConnectionSource source) -> proto::events::SignalConnectionSource {
	return static_cast<proto::events::SignalConnectionSource>(source);
}

/**
 * @brief Inverse of toProtoSource(), an out-of-range value from the wire isn't checked
 * @param source Proto value
 * @return C++ value
 */
static auto fromProtoSource(proto::events::SignalConnectionSource source) -> signals::ConnectionSource {
	return static_cast<signals::ConnectionSource>(source);
}

/**
 * @brief Writes a binding into the proto `oneof`
 * @param binding C++ binding
 * @param out     Message to fill
 */
static void toProtoBinding(const signals::ParamBinding& binding, proto::events::ParamBinding& out) {
	if (binding.kind == signals::ParamBinding::Kind::signal_arg) {
		out.set_signal_arg(binding.signal_arg);
	} else {
		out.set_literal(binding.literal);
	}
}

/**
 * @brief Reads a binding from the proto `oneof`; an unset `oneof` reads as signal argument 0
 * @param in Message
 * @return C++ binding
 */
static auto fromProtoBinding(const proto::events::ParamBinding& in) -> signals::ParamBinding {
	signals::ParamBinding binding;
	if (in.has_literal()) {
		binding.kind = signals::ParamBinding::Kind::literal;
		binding.literal = in.literal();
	} else {
		binding.signal_arg = in.signal_arg();
	}
	return binding;
}

/// Conversion between this event and the `proto.events` message of the same name
template<>
struct ProtoTraits<RequestSignalState> {
	/// Message generated from signals.proto
	using Proto = proto::events::RequestSignalState;
	/// The C++ event
	using Event = RequestSignalState;

	/**
	 * @param e Event to convert
	 * @return The message; UIDs become strings
	 */
	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_node(e.node);
		return p;
	}

	/**
	 * @param p Parsed message
	 * @return The event; a malformed UID string becomes UID 0 and logs an error
	 */
	static auto fromProto(const Proto& p) -> Event {
		Event e;
		e.node = toast::UID::fromString(p.node());
		return e;
	}
};

/// Makes the event above reachable from the C API under its message name
TOAST_PROTO_EVENT(RequestSignalState);

/// Conversion between this event and the `proto.events` message of the same name
template<>
struct ProtoTraits<SignalState> {
	/// Message generated from signals.proto
	using Proto = proto::events::SignalState;
	/// The C++ event
	using Event = SignalState;

	/**
	 * @param e Event to convert
	 * @return The message; UIDs become strings
	 */
	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_node(e.node);
		p.set_error(e.error);
		for (const auto& signal : e.signals) {
			auto* ps = p.add_signals();
			ps->set_declaring_type(signal.declaring_type);
			ps->set_signal(signal.signal);
			for (const auto& argument : signal.arguments) {
				ps->add_arguments(argument);
			}
			for (const auto& connection : signal.connections) {
				auto* pc = ps->add_connections();
				pc->set_target_uid(connection.target);
				pc->set_target_name(connection.target_name);
				pc->set_target_type(connection.target_type);
				pc->set_function(connection.function);
				pc->set_source(toProtoSource(connection.source));
				pc->set_forwards_args(connection.forwards_args);
				for (const auto& binding : connection.bindings) {
					toProtoBinding(binding, *pc->add_bindings());
				}
			}
		}
		return p;
	}

	/**
	 * @param p Parsed message
	 * @return The event; a malformed UID string becomes UID 0 and logs an error
	 */
	static auto fromProto(const Proto& p) -> Event {
		Event e;
		e.node = toast::UID::fromString(p.node());
		e.error = p.error();
		for (const auto& ps : p.signals()) {
			auto& signal = e.signals.emplace_back();
			signal.declaring_type = ps.declaring_type();
			signal.signal = ps.signal();
			signal.arguments.assign(ps.arguments().begin(), ps.arguments().end());
			for (const auto& pc : ps.connections()) {
				auto& connection = signal.connections.emplace_back(
				    SignalConnection {
				      toast::UID::fromString(pc.target_uid()),
				      pc.target_name(),
				      pc.target_type(),
				      pc.function(),
				      fromProtoSource(pc.source()),
				      pc.forwards_args(),
				      {}
				    }
				);
				for (const auto& binding : pc.bindings()) {
					connection.bindings.push_back(fromProtoBinding(binding));
				}
			}
		}
		return e;
	}
};

/// Makes the event above reachable from the C API under its message name
TOAST_PROTO_EVENT(SignalState);

/// Conversion between this event and the `proto.events` message of the same name
template<>
struct ProtoTraits<RequestSignalCallables> {
	/// Message generated from signals.proto
	using Proto = proto::events::RequestSignalCallables;
	/// The C++ event
	using Event = RequestSignalCallables;

	/**
	 * @param e Event to convert
	 * @return The message; UIDs become strings
	 */
	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_request(e.request);
		p.set_source_node(e.source_node);
		p.set_declaring_type(e.declaring_type);
		p.set_signal(e.signal);
		p.set_target_node(e.target_node);
		return p;
	}

	/**
	 * @param p Parsed message
	 * @return The event; a malformed UID string becomes UID 0 and logs an error
	 */
	static auto fromProto(const Proto& p) -> Event {
		Event e;
		e.request = p.request();
		e.source_node = toast::UID::fromString(p.source_node());
		e.declaring_type = p.declaring_type();
		e.signal = p.signal();
		e.target_node = toast::UID::fromString(p.target_node());
		return e;
	}
};

/// Makes the event above reachable from the C API under its message name
TOAST_PROTO_EVENT(RequestSignalCallables);

/// Conversion between this event and the `proto.events` message of the same name
template<>
struct ProtoTraits<SignalCallables> {
	/// Message generated from signals.proto
	using Proto = proto::events::SignalCallables;
	/// The C++ event
	using Event = SignalCallables;

	/**
	 * @param e Event to convert
	 * @return The message; UIDs become strings
	 */
	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_request(e.request);
		p.set_target_node(e.target_node);
		p.set_error(e.error);
		for (const auto& callable : e.callables) {
			auto* pc = p.add_callables();
			pc->set_name(callable.name);
			pc->set_has_cpp(callable.has_cpp);
			pc->set_has_lua(callable.has_lua);
			pc->set_compatible(callable.compatible);
			pc->set_already_connected(callable.already_connected);
			pc->set_forwards_args(callable.forwards_args);
			pc->set_disabled_reason(callable.disabled_reason);
			pc->set_declaring_class(callable.declaring_class);
			for (const auto& parameter : callable.parameters) {
				auto* pp = pc->add_parameters();
				pp->set_name(parameter.name);
				pp->set_type(parameter.type);
			}
		}
		return p;
	}

	/**
	 * @param p Parsed message
	 * @return The event; a malformed UID string becomes UID 0 and logs an error
	 */
	static auto fromProto(const Proto& p) -> Event {
		Event e;
		e.request = p.request();
		e.target_node = toast::UID::fromString(p.target_node());
		e.error = p.error();
		for (const auto& pc : p.callables()) {
			auto& callable = e.callables.emplace_back();
			callable.name = pc.name();
			callable.has_cpp = pc.has_cpp();
			callable.has_lua = pc.has_lua();
			callable.compatible = pc.compatible();
			callable.already_connected = pc.already_connected();
			callable.forwards_args = pc.forwards_args();
			callable.disabled_reason = pc.disabled_reason();
			callable.declaring_class = pc.declaring_class();
			for (const auto& pp : pc.parameters()) {
				callable.parameters.push_back({pp.name(), pp.type()});
			}
		}
		return e;
	}
};

/// Makes the event above reachable from the C API under its message name
TOAST_PROTO_EVENT(SignalCallables);

/// Conversion between this event and the `proto.events` message of the same name
template<>
struct ProtoTraits<AddSignalConnection> {
	/// Message generated from signals.proto
	using Proto = proto::events::AddSignalConnection;
	/// The C++ event
	using Event = AddSignalConnection;

	/**
	 * @param e Event to convert
	 * @return The message; UIDs become strings
	 */
	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_source_node(e.source_node);
		p.set_declaring_type(e.declaring_type);
		p.set_signal(e.signal);
		p.set_target_node(e.target_node);
		p.set_function(e.function);
		p.set_forwards_args(e.forwards_args);
		for (const auto& binding : e.bindings) {
			toProtoBinding(binding, *p.add_bindings());
		}
		return p;
	}

	/**
	 * @param p Parsed message
	 * @return The event; a malformed UID string becomes UID 0 and logs an error
	 */
	static auto fromProto(const Proto& p) -> Event {
		Event e;
		e.source_node = toast::UID::fromString(p.source_node());
		e.declaring_type = p.declaring_type();
		e.signal = p.signal();
		e.target_node = toast::UID::fromString(p.target_node());
		e.function = p.function();
		e.forwards_args = p.forwards_args();
		for (const auto& binding : p.bindings()) {
			e.bindings.push_back(fromProtoBinding(binding));
		}
		return e;
	}
};

/// Makes the event above reachable from the C API under its message name
TOAST_PROTO_EVENT(AddSignalConnection);

/// Conversion between this event and the `proto.events` message of the same name
template<>
struct ProtoTraits<RemoveSignalConnection> {
	/// Message generated from signals.proto
	using Proto = proto::events::RemoveSignalConnection;
	/// The C++ event
	using Event = RemoveSignalConnection;

	/**
	 * @param e Event to convert
	 * @return The message; UIDs become strings
	 */
	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_source_node(e.source_node);
		p.set_declaring_type(e.declaring_type);
		p.set_signal(e.signal);
		p.set_target_node(e.target_node);
		p.set_function(e.function);
		return p;
	}

	/**
	 * @param p Parsed message
	 * @return The event; a malformed UID string becomes UID 0 and logs an error
	 */
	static auto fromProto(const Proto& p) -> Event {
		Event e;
		e.source_node = toast::UID::fromString(p.source_node());
		e.declaring_type = p.declaring_type();
		e.signal = p.signal();
		e.target_node = toast::UID::fromString(p.target_node());
		e.function = p.function();
		return e;
	}
};

/// Makes the event above reachable from the C API under its message name
TOAST_PROTO_EVENT(RemoveSignalConnection);

/// Conversion between this event and the `proto.events` message of the same name
template<>
struct ProtoTraits<ClearEditorSignalConnections> {
	/// Message generated from signals.proto
	using Proto = proto::events::ClearEditorSignalConnections;
	/// The C++ event
	using Event = ClearEditorSignalConnections;

	/**
	 * @param e Event to convert
	 * @return The message; UIDs become strings
	 */
	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_source_node(e.source_node);
		p.set_declaring_type(e.declaring_type);
		p.set_signal(e.signal);
		return p;
	}

	/**
	 * @param p Parsed message
	 * @return The event; a malformed UID string becomes UID 0 and logs an error
	 */
	static auto fromProto(const Proto& p) -> Event {
		Event e;
		e.source_node = toast::UID::fromString(p.source_node());
		e.declaring_type = p.declaring_type();
		e.signal = p.signal();
		return e;
	}
};

/// Makes the event above reachable from the C API under its message name
TOAST_PROTO_EVENT(ClearEditorSignalConnections);

}

/**
 * @file census_events.cpp
 * @brief Teaches the proto bridge to turn the census events into protobuf messages and back.
 */

#include "census/census_events.hpp"

#include "census_events.pb.h"

#include <toast/events/proto_event.hpp>

namespace event {

//! [traits]
template<>
struct ProtoTraits<RequestNodeCensus> {
	using Proto = proto::events::RequestNodeCensus;
	using Event = RequestNodeCensus;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_include_disabled(e.include_disabled);
		return p;
	}

	static auto fromProto(const Proto& p) -> Event {
		Event e;
		e.include_disabled = p.include_disabled();
		return e;
	}
};

TOAST_PROTO_EVENT(RequestNodeCensus);
//! [traits]

template<>
struct ProtoTraits<NodeCensusReport> {
	using Proto = proto::events::NodeCensusReport;
	using Event = NodeCensusReport;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_request(e.request);
		for (const CensusOwner& owner : e.owners) {
			auto* out = p.add_owners();
			out->set_name(owner.name);
			out->set_drawn(owner.drawn);
			out->set_advancing(owner.advancing);
		}
		p.set_tree(e.tree);
		p.set_total(e.total);
		for (const auto& [type, count] : e.types) {
			auto* t = p.add_counts();
			t->set_type(type);
			t->set_count(count);
		}
		return p;
	}

	static auto fromProto(const Proto& p) -> Event {
		Event e;
		e.request = p.request();
		for (const auto& owner : p.owners()) {
			e.owners.push_back({.name = owner.name(), .drawn = owner.drawn(), .advancing = owner.advancing()});
		}
		e.tree = p.tree();
		e.total = p.total();
		for (const auto& t : p.counts()) {
			e.types.emplace_back(t.type(), t.count());
		}
		return e;
	}
};

TOAST_PROTO_EVENT(NodeCensusReport);

template<>
struct ProtoTraits<SetTypeEnabled> {
	using Proto = proto::events::SetTypeEnabled;
	using Event = SetTypeEnabled;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_type(e.type);
		p.set_enabled(e.enabled);
		return p;
	}

	static auto fromProto(const Proto& p) -> Event {
		Event e;
		e.type = p.type();
		e.enabled = p.enabled();
		return e;
	}
};

TOAST_PROTO_EVENT(SetTypeEnabled);

}

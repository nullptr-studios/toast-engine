/**
 * @file census_events.hpp
 * @brief The C++ side of the census messages: plain event structs the rest of the extension uses.
 */

#pragma once

#include <string>
#include <toast/events/event.hpp>
#include <toast/types.hpp>
#include <utility>
#include <vector>

namespace event {

//! [events]
/// The editor asks for a census. Arrives on the main thread, during the next frame's event poll.
struct RequestNodeCensus : Event<RequestNodeCensus> {
	bool include_disabled = false;
};

/// One node tree (node owner) the engine has.
struct CensusOwner {
	std::string name;
	bool drawn = false;
	bool advancing = false;
};

/// The answer. Sending it from C++ is enough: the proto bridge forwards it to the editor.
struct NodeCensusReport : Event<NodeCensusReport> {
	u32 request = 0;
	std::vector<CensusOwner> owners;
	std::string tree;                                  ///< Root node of the counted tree
	u32 total = 0;
	std::vector<std::pair<std::string, u32>> types;    ///< type name, count; most common first
};

//! [events]

/// Turn every node of one type in the active tab on or off. Recorded as one undo step.
struct SetTypeEnabled : Event<SetTypeEnabled> {
	std::string type;
	bool enabled = true;
};

}

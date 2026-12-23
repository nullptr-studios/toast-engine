/**
 * @file signals_events.hpp
 * @author Xein
 * @date 08 Sep 2026
 * @api TOAST_API
 * @brief The events behind the editor's signal panel, mirrored in `protos/signals.proto`
 *
 * The C# panel sends the request events; the editor's native workspace
 * (`toast-editor/src/editor/workspace.cpp`) handles them on the active
 * workspace, consumes them, and answers with SignalState or SignalCallables.
 * Every type here is exposed with TOAST_PROTO_EVENT() in signals_events.cpp.
 *
 * @ingroup api_signals
 * @see @ref manual_signals, @ref editor_manual_workspace
 */

#pragma once

#include <cstdint>
#include <string>
#include <toast/events/event.hpp>
#include <toast/events/signal_types.hpp>
#include <toast/types.hpp>
#include <toast/uid.hpp>
#include <vector>

namespace event {

/// One connection as the signal panel lists it
struct SignalConnection {
	toast::UID target;                              ///< Target node
	std::string target_name;                        ///< Its display name
	std::string target_type;                        ///< Its node type name
	std::string function;                           ///< Function called on it
	signals::ConnectionSource source =
	    signals::ConnectionSource::unknown;         ///< Who made the connection; only `editor` ones are editable in the panel
	bool forwards_args = true;                      ///< Signal arguments are passed on
	std::vector<signals::ParamBinding> bindings;    ///< Per-parameter bindings
};

/// One signal of a node and its connections
struct SignalStateEntry {
	std::string declaring_type;                   ///< Class that declares it, to tell apart same-named signals up the hierarchy
	std::string signal;                           ///< Member name
	std::vector<SignalConnection> connections;    ///< Current connections
	std::vector<std::string> arguments;           ///< Argument type names, in order
};

/// Editor to engine: send me SignalState for this node
struct RequestSignalState : Event<RequestSignalState> {
	toast::UID node;    ///< Node selected in the panel
};

/// Engine to editor: every signal of a node with its connections
struct SignalState : Event<SignalState> {
	toast::UID node;                          ///< Node it describes
	std::vector<SignalStateEntry> signals;    ///< The node's signals and their connections
	std::string error;                        ///< Set instead of `signals` when the node no longer exists
};

/// Editor to engine: which functions of the target could this signal connect to?
struct RequestSignalCallables : Event<RequestSignalCallables> {
	u64 request = 0;               ///< Echoed back in SignalCallables so stale answers can be dropped
	toast::UID source_node;        ///< Node that owns the signal
	std::string declaring_type;    ///< Class declaring the signal
	std::string signal;            ///< Signal name
	toast::UID target_node;        ///< Candidate target
};

/// One parameter of a callable
struct SignalParameter {
	std::string name;    ///< Parameter name
	std::string type;    ///< Type as spelled in reflection or the Lua annotation
};

/// One function of the target, and whether it can be connected
struct SignalCallable {
	std::string name;                           ///< Function name
	std::vector<SignalParameter> parameters;    ///< Its parameters
	bool has_cpp = false;                       ///< A reflected C++ method exists
	bool has_lua = false;                       ///< A script on the node defines it
	bool compatible = false;    ///< Can be connected at all: a C++ method must return void, and no parameter may be a container
	bool already_connected = false;    ///< An identical connection exists
	bool forwards_args = true;         ///< Default forwarding for a new connection: on when the function takes parameters
	std::string disabled_reason;       ///< Why the panel grays it out, if it does
	std::string declaring_class;       ///< Class or script that defines it
};

/// Engine to editor: answer to RequestSignalCallables
struct SignalCallables : Event<SignalCallables> {
	u64 request = 0;                          ///< Copied from the request
	toast::UID target_node;                   ///< Target the list is for
	std::vector<SignalCallable> callables;    ///< Candidate functions
	std::string error;                        ///< Set when the request couldn't be answered
};

/// Editor to engine: connect a signal to a function, as an `editor` connection
struct AddSignalConnection : Event<AddSignalConnection> {
	toast::UID source_node;                         ///< Node that owns the signal
	std::string declaring_type;                     ///< Class declaring the signal
	std::string signal;                             ///< Signal name
	toast::UID target_node;                         ///< Node to call
	std::string function;                           ///< Function to call
	bool forwards_args = true;                      ///< Pass the signal's arguments
	std::vector<signals::ParamBinding> bindings;    ///< Per-parameter bindings, or empty
};

/// Editor to engine: remove one `editor` connection
struct RemoveSignalConnection : Event<RemoveSignalConnection> {
	toast::UID source_node;        ///< Node that owns the signal
	std::string declaring_type;    ///< Class declaring the signal
	std::string signal;            ///< Signal name
	toast::UID target_node;        ///< Connected node
	std::string function;          ///< Connected function
};

/// Editor to engine: remove every `editor` connection of one signal
struct ClearEditorSignalConnections : Event<ClearEditorSignalConnections> {
	toast::UID source_node;        ///< Node that owns the signal
	std::string declaring_type;    ///< Class declaring the signal
	std::string signal;            ///< Signal name
};

}

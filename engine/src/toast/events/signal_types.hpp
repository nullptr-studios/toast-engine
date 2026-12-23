/**
 * @file signal_types.hpp
 * @author Dante Harper
 * @date 09 Sep 26
 * @api TOAST_API
 * @brief Plain data shared by signals, their bindings and the editor protocol
 * @ingroup api_signals
 */

#pragma once

#include <any>
#include <cstdint>
#include <string>
#include <toast/types.hpp>
#include <toast/uid.hpp>
#include <vector>

/// Per-node signals: synchronous, typed callbacks that one node fires and others connect to
namespace signals {

/**
 * @brief Who made a connection
 *
 * Signal::clear() and Signal::disconnect() filter by it, so the editor can
 * wipe and rebuild its own connections without touching the ones your code
 * or a script made at runtime. The values match `SignalConnectionSource` in
 * `protos/signals.proto`.
 */
enum class ConnectionSource : u8 {
	unknown,    ///< Not set, the engine never makes connections with this value
	cpp,        ///< Made from C++ (the default for Signal::connect())
	lua,        ///< Made by a Lua script
	editor,     ///< Made in the editor's signal panel and saved with the prefab
};

/**
 * @brief Argument pack for a signal whose arguments are only known at runtime
 *
 * `Signal<DynamicArgs>` is what Lua-declared signals use. The values are
 * passed straight through to the target's scripts.
 */
struct DynamicArgs {
	std::vector<std::any> values;    ///< The arguments, in order
};

/**
 * @brief Where one parameter of the target function gets its value from
 *
 * Bindings let a connection call a function whose parameters don't line up
 * with the signal's: reorder the signal's arguments, drop some, or pass fixed
 * values. An empty binding list means "forward the signal's arguments as-is"
 * (or none, if the connection doesn't forward).
 */
struct ParamBinding {
	/// The two places a value can come from
	enum class Kind : u8 {
		signal_arg,                    ///< Argument number `signal_arg` of the fired signal
		literal,                       ///< The text in `literal`, parsed into the parameter's type when the connection is made
	};

	Kind kind = Kind::signal_arg;    ///< Which of the two fields below is used
	u32 signal_arg = 0;              ///< Zero-based index into the signal's arguments
	std::string literal;             ///< Text form of a fixed value, see literalToAny() for the accepted formats

	/// @return `true` when every field matches
	auto operator==(const ParamBinding&) const -> bool = default;
};

/**
 * @brief A read-only description of one connection, as Signal::connections() reports it
 *
 * Lambda connections show up with `function` set to "Unnamed".
 */
struct ConnectionInfo {
	toast::UID target;                                      ///< UID of the node the connection calls into
	std::string function;                                   ///< Name of the function called on the target
	ConnectionSource source = ConnectionSource::unknown;    ///< Who made it
	bool forwards_args = true;                              ///< Signal arguments are passed on when there are no bindings
	std::vector<ParamBinding> bindings;                     ///< Per-parameter bindings; empty when it forwards or drops all
};

}

/**
 * @file channel.hpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief One DAP peer of the session: the client, lldb-dap or the engine
 *
 * @ingroup api_tool_dap
 */

#pragma once

#include <functional>
#include <nlohmann/json.hpp>

namespace toast_dap {

/**
 * @brief Sends and receives whole DAP messages
 *
 * Everything runs on the session's thread: callbacks are never called from inside send().
 */
class Channel {
public:
	Channel() = default;
	virtual ~Channel() = default;
	Channel(const Channel&) = delete;
	auto operator=(const Channel&) -> Channel& = delete;

	/**
	 * @brief Connects or starts the peer
	 * @param how  What the peer needs, such as `{"port": 5000}`
	 * @throws std::runtime_error with a message for the user
	 */
	virtual void open(const nlohmann::json& how) = 0;

	/// @param message  A complete DAP message; ignored if the peer is gone
	virtual void send(const nlohmann::json& message) = 0;

	/// Drops the peer; on_close isn't called for it
	virtual void close() = 0;

	std::function<void(const nlohmann::json&)> on_message;    ///< Called with each message
	std::function<void()> on_close;                           ///< Called once if the peer goes away by itself
};

}

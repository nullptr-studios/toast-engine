/**
 * @file tcp_channel.hpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief DAP over a localhost socket
 * @ingroup api_tool_dap
 */

#pragma once

#include "channel.hpp"
#include "dap_stream.hpp"

#include <array>
#include <asio.hpp>
#include <memory>

namespace toast_dap {

class TcpChannel : public Channel {
public:
	explicit TcpChannel(asio::io_context& io) : m_io(io) { }

	~TcpChannel() override { close(); }

	/// @param how  `{"port": 5000}`
	void open(const nlohmann::json& how) override;
	void send(const nlohmann::json& message) override;
	void close() override;
	void adopt(asio::ip::tcp::socket socket);

private:
	struct Connection {
		asio::ip::tcp::socket socket;
		DapDecoder decoder;
		std::array<char, 65536> bytes {};
	};

	void read(const std::shared_ptr<Connection>& from);
	void lost(const std::shared_ptr<Connection>& from);

	asio::io_context& m_io;
	std::shared_ptr<Connection> m_connection;
};

}

/**
 * @file tcp_channel.cpp
 * @ingroup api_tool_dap
 */

#include "tcp_channel.hpp"

#include <stdexcept>

namespace toast_dap {

using asio::ip::tcp;

void TcpChannel::open(const nlohmann::json& how) {
	tcp::socket socket(m_io);
	std::error_code error;
	socket.connect({asio::ip::address_v4::loopback(), how.at("port").get<asio::ip::port_type>()}, error);
	if (error) {
		throw std::runtime_error("Nobody listens there");
	}
	adopt(std::move(socket));
}

void TcpChannel::adopt(tcp::socket socket) {
	std::error_code ignored;
	socket.set_option(tcp::no_delay(true), ignored);
	m_connection = std::make_shared<Connection>(std::move(socket));
	read(m_connection);
}

void TcpChannel::read(const std::shared_ptr<Connection>& from) {
	from->socket.async_read_some(asio::buffer(from->bytes), [this, from](std::error_code error, size_t count) {
		if (from != m_connection) {
			return;    // closed by us
		}
		if (error) {
			lost(from);
			return;
		}
		try {
			from->decoder.feed({from->bytes.data(), count});
			while (auto message = from->decoder.next()) {
				on_message(*message);
				if (from != m_connection) {
					return;
				}
			}
		} catch (const std::runtime_error&) {
			lost(from);    // not DAP
			return;
		}
		read(from);
	});
}

void TcpChannel::lost(const std::shared_ptr<Connection>& from) {
	if (from == m_connection) {
		close();
		on_close();
	}
}

void TcpChannel::send(const nlohmann::json& message) {
	if (!m_connection) {
		return;
	}
	std::error_code error;
	asio::write(m_connection->socket, asio::buffer(encode(message)), error);
	// a failure shows up in the read that's always waiting
}

void TcpChannel::close() {
	if (const auto connection = std::exchange(m_connection, nullptr)) {
		std::error_code ignored;
		connection->socket.shutdown(tcp::socket::shutdown_both, ignored);
		connection->socket.close(ignored);
	}
}

}

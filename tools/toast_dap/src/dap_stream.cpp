/**
 * @file dap_stream.cpp
 * @ingroup api_tool_dap
 */

#include "dap_stream.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <format>
#include <stdexcept>

namespace toast_dap {

namespace _detail {

constexpr std::size_t k_max_body = std::size_t {64} * 1024 * 1024;    ///< Larger bodies mean a corrupt stream
constexpr std::size_t k_max_header = 4096;                            ///< Same for a header that never ends
constexpr std::string_view k_header_end = "\r\n\r\n";
constexpr std::string_view k_length_name = "content-length:";

/**
 * @brief Finds `Content-Length` in a header block
 * @param header  Everything before the blank line
 * @return The body size
 */
static auto bodyLength(std::string_view header) -> std::size_t {
	while (!header.empty()) {
		const std::size_t end = header.find("\r\n");
		const std::string_view line = header.substr(0, end);
		header.remove_prefix(end == std::string_view::npos ? header.size() : end + 2);

		const auto same_letter = [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == b; };
		if (line.size() < k_length_name.size() ||
		    !std::equal(k_length_name.begin(), k_length_name.end(), line.begin(), [&](char b, char a) {
			    return same_letter(a, b);
		    })) {
			continue;
		}
		std::string_view text = line.substr(k_length_name.size());
		text.remove_prefix(std::min(text.find_first_not_of(' '), text.size()));

		std::size_t length = 0;
		const auto [last, error] = std::from_chars(text.data(), text.data() + text.size(), length);
		if (error != std::errc {} || last != text.data() + text.size() || length > k_max_body) {
			throw std::runtime_error(std::format("bad DAP Content-Length '{}'", text));
		}
		return length;
	}
	throw std::runtime_error("DAP header without Content-Length");
}

}

using namespace _detail;

void DapDecoder::feed(std::string_view bytes) {
	m_buffer += bytes;
}

auto DapDecoder::next() -> std::optional<nlohmann::json> {
	const std::size_t header_size = m_buffer.find(k_header_end);
	if (header_size == std::string::npos) {
		if (m_buffer.size() > k_max_header) {
			throw std::runtime_error("DAP header is too long");
		}
		return std::nullopt;
	}

	const std::size_t body_start = header_size + k_header_end.size();
	const std::size_t length = bodyLength(std::string_view(m_buffer).substr(0, header_size));
	if (m_buffer.size() - body_start < length) {
		return std::nullopt;
	}

	const std::string body = m_buffer.substr(body_start, length);
	m_buffer.erase(0, body_start + length);
	try {
		return nlohmann::json::parse(body);
	} catch (const nlohmann::json::exception& e) { throw std::runtime_error(std::format("bad DAP body: {}", e.what())); }
}

auto encode(const nlohmann::json& message) -> std::string {
	const std::string body = message.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
	return std::format("Content-Length: {}\r\n\r\n{}", body.size(), body);
}

}

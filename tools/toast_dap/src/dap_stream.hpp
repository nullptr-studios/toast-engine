/**
 * @file dap_stream.hpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief Debug Adapter Protocol framing
 * @ingroup api_tool_dap
 */

#pragma once

#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>

namespace toast_dap {

/**
 * @brief Turns a byte stream into messages, however the reads split them
 *
 * @code
 * decoder.feed(bytes_just_read);
 * while (auto message = decoder.next()) {
 *     handle(*message);
 * }
 * @endcode
 */
class DapDecoder {
public:
	/**
	 * @brief Adds bytes read from the peer
	 * @param bytes  Any amount, ending anywhere
	 */
	void feed(std::string_view bytes);

	/**
	 * @brief Takes the next complete message
	 * @return The message, or nullopt until more bytes arrive
	 * @throws std::runtime_error on a bad header or body; the stream can't be trusted after that, close it
	 */
	auto next() -> std::optional<nlohmann::json>;

private:
	std::string m_buffer;    ///< Bytes not consumed yet
};

/**
 * @brief Frames one message
 * @param message  Any JSON; invalid UTF-8 in strings is replaced, not rejected
 * @return Header and body, ready to write
 */
[[nodiscard]]
auto encode(const nlohmann::json& message) -> std::string;

}

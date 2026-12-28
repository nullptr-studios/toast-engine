/**
 * @file native_client.hpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief Finds, starts and talks to lldb-dap
 *
 * @ingroup api_tool_dap
 */

#pragma once

#include "channel.hpp"
#include "dap_stream.hpp"
#include "process.hpp"

#include <asio/io_context.hpp>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace toast_dap {

/**
 * @brief Looks for a program
 * @param name       File name without extension
 * @param given      Path the user gave, nothing else is tried then
 * @param path       Folders of `PATH`
 * @param fallbacks  Folders to try last
 * @return Its path
 * @throws std::runtime_error saying where it looked
 */
auto findProgram(
    const std::string& name, const std::optional<std::filesystem::path>& given, const std::vector<std::filesystem::path>& path,
    const std::vector<std::filesystem::path>& fallbacks
) -> std::filesystem::path;

/// lldb-dap as a child process
class NativeClient : public Channel {
public:
	/**
	 * @param io     Where callbacks run
	 * @param given  `--lldb-dap`
	 */
	NativeClient(asio::io_context& io, std::optional<std::filesystem::path> given);

	void open(const nlohmann::json& how) override;
	void send(const nlohmann::json& message) override;
	void close() override;

private:
	asio::io_context& m_io;
	std::optional<std::filesystem::path> m_given;
	DapDecoder m_decoder;
	std::unique_ptr<Process> m_process;
};

}

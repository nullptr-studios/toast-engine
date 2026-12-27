/**
 * @file native_client.cpp
 * @ingroup api_tool_dap
 */

#include "native_client.hpp"

#include "sources.hpp"

#include <asio/post.hpp>
#include <cstdlib>
#include <format>
#include <stdexcept>

namespace toast_dap {

namespace fs = std::filesystem;

namespace _detail {

static auto pathFolders() -> std::vector<fs::path> {
	std::vector<fs::path> folders;
	const char* text = std::getenv("PATH");
	std::string rest = text != nullptr ? text : "";
#if defined(_WIN32)
	constexpr char k_separator = ';';
#else
	constexpr char k_separator = ':';
#endif
	while (!rest.empty()) {
		const size_t end = std::min(rest.find(k_separator), rest.size());
		if (end > 0) {
			folders.emplace_back(rest.substr(0, end));
		}
		rest.erase(0, end + 1);
	}
	return folders;
}

static auto usualFolders() -> std::vector<fs::path> {
#if defined(_WIN32)
	return {"C:/Program Files/LLVM/bin"};
#else
	return {"/usr/lib/llvm/bin", "/usr/local/opt/llvm/bin", "/opt/homebrew/opt/llvm/bin"};
#endif
}

}

using namespace _detail;

auto findProgram(
    const std::string& name, const std::optional<fs::path>& given, const std::vector<fs::path>& path,
    const std::vector<fs::path>& fallbacks
) -> fs::path {
	std::error_code error;
	if (given) {
		if (fs::is_regular_file(*given, error)) {
			return *given;
		}
		throw std::runtime_error(std::format("There's no {} at {}", name, toUtf8(*given)));
	}
#if defined(_WIN32)
	const std::string file = name + ".exe";
#else
	const std::string file = name;
#endif
	std::string looked = "PATH";
	for (const fs::path& folder : path) {
		if (fs::is_regular_file(folder / file, error)) {
			return folder / file;
		}
	}
	for (const fs::path& folder : fallbacks) {
		if (fs::is_regular_file(folder / file, error)) {
			return folder / file;
		}
		looked += ", " + toUtf8(folder);
	}
	throw std::runtime_error(
	    std::format("{} wasn't found, it comes with LLVM. Looked in {}. Install LLVM or pass --{} <path>", file, looked, name)
	);
}

NativeClient::NativeClient(asio::io_context& io, std::optional<fs::path> given) : m_io(io), m_given(std::move(given)) { }

void NativeClient::open(const nlohmann::json& /*how*/) {
	const fs::path program = findProgram("lldb-dap", m_given, pathFolders(), usualFolders());
	m_process = std::make_unique<Process>(
	    program,
	    // LLVM 23 debugs through lldb-server on Windows, which kills the process when it detaches
	    std::vector<std::pair<std::string, std::string>> {
	      {"LLDB_USE_LLDB_SERVER", "0"}
	},
	    [this](std::string bytes) {
		    asio::post(m_io, [this, bytes = std::move(bytes)] {
			    if (!m_process) {
				    return;
			    }
			    try {
				    m_decoder.feed(bytes);
				    while (auto message = m_decoder.next()) {
					    on_message(*message);
				    }
			    } catch (const std::runtime_error&) {
				    close();
				    on_close();
			    }
		    });
	    },
	    [this] {
		    asio::post(m_io, [this] {
			    if (m_process) {
				    close();
				    on_close();
			    }
		    });
	    }
	);
}

void NativeClient::send(const nlohmann::json& message) {
	if (m_process) {
		m_process->write(encode(message));
	}
}

void NativeClient::close() {
	m_process.reset();
}

}

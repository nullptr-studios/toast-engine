/**
 * @file remote_config.hpp
 * @author Xein
 * @date 25 Oct 2026
 * @brief Where finished session logs are uploaded
 * @ingroup api_tool_logserver
 */

#pragma once

#include <cstdlib>
#include <string>

namespace log_server {

/**
 * @brief Base URL of the log collection service, without a trailing slash
 *
 * `KENZO_REMOTE_URL` overrides the built-in `http://kenzo.nullptr.es:8080`,
 * which is how the checks point uploads at a local fake server. Set
 * `KENZO_NO_UPLOAD=1` instead to skip uploading altogether.
 *
 * @return The URL, read from the environment on every call
 */
inline auto remoteBaseUrl() -> std::string {
	std::string url = "http://kenzo.nullptr.es:8080";
	if (const char* env = std::getenv("KENZO_REMOTE_URL"); env != nullptr && *env != '\0') {
		url = env;
	}
	while (!url.empty() && url.back() == '/') {
		url.pop_back();
	}
	return url;
}

}    // namespace log_server

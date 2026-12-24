/**
 * @file missing_types.cpp
 * @ingroup api_world
 */

#include "missing_types.hpp"

#include <mutex>

namespace toast::world {

namespace _detail {
static std::mutex g_mutex;                      ///< Guards g_missing
static std::map<std::string, u32> g_missing;    ///< Type name to count since the last take
}

using namespace _detail;

void recordMissingType(std::string_view type) {
	std::scoped_lock lock(g_mutex);
	++g_missing[std::string(type)];
}

auto takeMissingTypes() -> std::map<std::string, u32> {
	std::scoped_lock lock(g_mutex);
	return std::exchange(g_missing, {});
}

}

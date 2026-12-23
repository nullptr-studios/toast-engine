/**
 * @file time_params.cpp
 * @ingroup api_time
 */

#include "time_params.hpp"

namespace toast {

auto timeParams() -> TimeParams& {
	static TimeParams instance;
	return instance;
}

}

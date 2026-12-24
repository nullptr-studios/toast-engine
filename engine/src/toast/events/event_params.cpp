/**
 * @file event_params.cpp
 * @ingroup api_events
 */

#include "event_params.hpp"

namespace event {

auto eventParams() -> EventParams& {
	static EventParams instance;
	return instance;
}

}

/**
 * @file world_params.cpp
 * @ingroup api_ticking
 */

#include "world_params.hpp"

namespace toast {

auto worldParams() -> WorldParams& {
	static WorldParams instance;
	return instance;
}

}

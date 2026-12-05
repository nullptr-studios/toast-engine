#include "procedural_pool.hpp"

#include "voxel_params.hpp"

#if defined(TOAST_DEV_TOOLS)
#include <atomic>
#endif

namespace voxel {

#if defined(TOAST_DEV_TOOLS)
namespace {

std::atomic<const BrickPool*> created_procedural_pool {nullptr};

}
#endif

auto proceduralBrickPool() -> BrickPool& {
#if defined(TOAST_DEV_TOOLS)
	static BrickPool* pool = [] {
		auto* made = new BrickPool(static_cast<uint32_t>(voxelParams().procedural_bricks));
		created_procedural_pool.store(made, std::memory_order_release);
		return made;
	}();
#else
	static BrickPool* pool = new BrickPool(static_cast<uint32_t>(voxelParams().procedural_bricks));
#endif
	return *pool;
}

#if defined(TOAST_DEV_TOOLS)
auto createdProceduralBrickPool() -> const BrickPool* {
	return created_procedural_pool.load(std::memory_order_acquire);
}
#endif

}

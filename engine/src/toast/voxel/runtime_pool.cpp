#include "runtime_pool.hpp"

#include "voxel_params.hpp"

#if defined(TOAST_DEV_TOOLS)
#include <atomic>
#endif

namespace voxel {

#if defined(TOAST_DEV_TOOLS)
namespace {

std::atomic<const BrickPool*> created_runtime_pool {nullptr};

}
#endif

auto runtimeBrickPool() -> BrickPool& {
	// Leaked since volumes free bricks in destructors that can run during static teardown
#if defined(TOAST_DEV_TOOLS)
	static BrickPool* pool = [] {
		auto* made = new BrickPool(static_cast<uint32_t>(voxelParams().runtime_bricks));
		created_runtime_pool.store(made, std::memory_order_release);
		return made;
	}();
#else
	static BrickPool* pool = new BrickPool(static_cast<uint32_t>(voxelParams().runtime_bricks));
#endif
	return *pool;
}

#if defined(TOAST_DEV_TOOLS)
auto createdRuntimeBrickPool() -> const BrickPool* {
	return created_runtime_pool.load(std::memory_order_acquire);
}
#endif

auto runtimePoolMutex() -> TOAST_LOCKABLE_BASE(std::recursive_mutex) & {
	struct Holder {
		TOAST_LOCKABLE(std::recursive_mutex, mutex, "Voxel runtime pool");
	};

	// Leaked like the pool
	static auto* holder = new Holder;
	return holder->mutex;
}

}

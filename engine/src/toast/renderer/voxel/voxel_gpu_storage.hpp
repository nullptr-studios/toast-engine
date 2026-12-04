/**
 * @file voxel_gpu_storage.hpp
 * @author dario
 * @date 13/09/2026
 */

#pragma once
#include "toast/renderer/core/vulkan_resource_base.hpp"
#include "toast/renderer/voxel/voxel_change_history.hpp"

#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <toast/voxel/gpu_layout.hpp>
#include <unordered_map>
#include <vector>

namespace renderer {

class DescriptorWriter;

struct VoxelPackedScene {
	voxel::gpu::PackedPool pool;
	voxel::gpu::PackedScene scene;
};

/// Immutable once the storage is published
#if defined(TOAST_DEV_TOOLS)
struct VoxelStorageDebugInfo {
	struct BrickCensus {
		uint32_t uniform = 0;
		uint32_t shared = 0;
		uint32_t owned = 0;
	};

	/// Per record
	std::vector<std::string> node_names;
	std::vector<BrickCensus> bricks;

	uint64_t sequence = 0;
	double pack_ms = 0.0;
	uint32_t packed_slots = 0;
	uint32_t packed_palettes = 0;

	bool patched = false;
	uint32_t patched_bricks = 0;

	/// Only kept while a voxel debug view is active
	std::shared_ptr<const VoxelPackedScene> mirror;
};
#endif

class VoxelGpuSections;

/// Mirrors scene_trace.slang kTraceBrickBits
inline constexpr uint32_t k_brick_coord_bits = 10;

/// Bricks of one record packed as x | y << 10 | z << 20 for its brick BLAS
struct VoxelBrickList {
	std::vector<uint32_t> occupied;
	std::vector<uint32_t> glass;
	/// Grid indices of the glass bricks, the same bricks as glass
	std::vector<uint32_t> glass_indices;
	/// A BLAS built for other dims may hold boxes outside the volume
	glm::uvec3 dims {0};
	uint64_t hash = 0;
};

/// Immutable scene version and versions from small carves share buffers patched in place
class VoxelGpuStorage : public IVulkanResource {
public:
	/// In voxel_dda.slang binding order
	enum class Section : uint8_t {
		materials,
		occupancy,
		grids,
		coarse,
		palettes,
		records,
	};

	static constexpr size_t k_section_count = 6;

	/// New section buffers that a VoxelSceneUpload fills
	VoxelGpuStorage(std::vector<uint64_t> node_rids, std::vector<glm::uvec3> brick_dims);

	/// Ready at once over the buffers of @p previous and needs every patch up to @p patch_sequence applied
	VoxelGpuStorage(
	    std::vector<uint64_t> node_rids, std::vector<glm::uvec3> brick_dims, const VoxelGpuStorage& previous,
	    uint64_t patch_sequence
	);

	/// Unique per storage so a cache keyed on it notices every upload
	[[nodiscard]]
	auto generation() const noexcept -> uint64_t {
		return m_generation;
	}

	[[nodiscard]]
	auto recordIndexOf(uint64_t node_rid) const -> std::optional<uint32_t>;

	[[nodiscard]]
	auto recordBrickDims(uint32_t index) const -> glm::uvec3 {
		return index < m_brick_dims.size() ? m_brick_dims[index] : glm::uvec3(0);
	}

	[[nodiscard]]
	auto recordCount() const noexcept -> uint32_t {
		return static_cast<uint32_t>(m_node_rids.size());
	}

	[[nodiscard]]
	auto buffer(Section section) const -> vk::Buffer;

	[[nodiscard]]
	auto size(Section section) const -> vk::DeviceSize;

	/// Tick thread on a ready storage and nullopt when the pool outgrew the buffers or staging failed
	[[nodiscard]]
	auto queuePatch(const VulkanCore& core, const voxel::gpu::ScenePatch& patch) const -> std::optional<uint64_t>;

	/// Render thread before anything reads the sections and @p retired must outlive the frame
	void recordPendingPatches(vk::CommandBuffer cmd, std::vector<std::shared_ptr<void>>& retired) const;

	[[nodiscard]]
	auto nodeRid(uint32_t index) const -> uint64_t {
		return index < m_node_rids.size() ? m_node_rids[index] : 0;
	}

#if defined(TOAST_DEV_TOOLS)
	/// @note Main thread only and before the upload is queued
	void setDebugInfo(VoxelStorageDebugInfo info) { m_debug = std::move(info); }

	[[nodiscard]]
	auto debugInfo() const -> const VoxelStorageDebugInfo& {
		return m_debug;
	}
#endif

	/// @note Main thread only and before the upload is queued
	void setChangeHistory(VoxelChangeHistory history) { m_history = std::move(history); }

	[[nodiscard]]
	auto changeHistory() const -> const VoxelChangeHistory& {
		return m_history;
	}

	/// Per record grid indices of its glass bricks
	[[nodiscard]]
	auto glassBricks(uint32_t record) const -> std::span<const uint32_t> {
		const auto& list = brickList(record);
		return list ? std::span<const uint32_t>(list->glass_indices) : std::span<const uint32_t> {};
	}

	/// @note Main thread only and before the upload is queued
	void setBrickLists(std::vector<std::shared_ptr<const VoxelBrickList>> lists) { m_brick_lists = std::move(lists); }

	[[nodiscard]]
	auto brickList(uint32_t record) const -> const std::shared_ptr<const VoxelBrickList>& {
		static const std::shared_ptr<const VoxelBrickList> k_none;
		return record < m_brick_lists.size() ? m_brick_lists[record] : k_none;
	}

private:
	friend class VoxelSceneUpload;

	std::vector<uint64_t> m_node_rids;
	/// Sorted by rid then record so a binary search finds the first record of a rid
	std::vector<std::pair<uint64_t, uint32_t>> m_record_of;
	std::vector<glm::uvec3> m_brick_dims;

	std::shared_ptr<VoxelGpuSections> m_sections;

	/// Last in place patch this version needs and 0 for none
	uint64_t m_patch_sequence = 0;

	uint64_t m_generation = 0;

#if defined(TOAST_DEV_TOOLS)
	VoxelStorageDebugInfo m_debug;
#endif

	VoxelChangeHistory m_history;

	std::vector<std::shared_ptr<const VoxelBrickList>> m_brick_lists;
};

struct VoxelCollisionWorld {
	struct Volume {
		glm::mat4 world_to_voxel {1.0f};
		glm::vec3 bounds_center {0.0f};
		float bounds_radius = 0.0f;
		glm::vec3 box_min {0.0f};    // needs this for collisions
		glm::vec3 box_max {0.0f};
		uint32_t record_index = 0;
	};

	std::shared_ptr<const VoxelGpuStorage> storage;
	std::vector<Volume> volumes;
};

/// Mirrors voxel_dda.slang VoxelInstance
struct VoxelInstanceGpu {
	glm::mat4 voxel_to_world {1.0f};
	glm::mat4 world_to_voxel {1.0f};
	glm::mat4 previous_voxel_to_world {1.0f};
	uint32_t record_index = 0;
	uint32_t pad0 = 0;
	uint32_t flags = 0;
	/// First global coarse cell of this instance in the VoxelPass cell cull
	uint32_t cell_base = 0;
};

static_assert(sizeof(VoxelInstanceGpu) == 208, "VoxelInstanceGpu is mirrored by voxel_dda.slang VoxelInstance");

/// Bit 0 of VoxelInstanceGpu::flags with the meaning of k_instance_no_motion
inline constexpr uint32_t k_voxel_instance_no_motion = 1u << 0;

/// Bit 1 of VoxelInstanceGpu::flags so voxel.slang flips the box winding
inline constexpr uint32_t k_voxel_instance_mirrored = 1u << 1;

/// Voxel (x y z) occupies [x x + 1] in the space the instance maps from
[[nodiscard]]
auto makeVoxelInstance(
    const glm::mat4& model, const glm::mat4& inverse_model, const glm::mat4& previous_model, bool has_previous,
    uint32_t record_index
) -> VoxelInstanceGpu;

/// Mirrors voxel_dda.slang VoxelBuffers, zero for a buffer the pass never reads
struct VoxelBufferAddresses {
	vk::DeviceAddress materials = 0;
	vk::DeviceAddress occupancy = 0;
	vk::DeviceAddress grids = 0;
	vk::DeviceAddress coarse = 0;
	vk::DeviceAddress palettes = 0;
	vk::DeviceAddress records = 0;
	vk::DeviceAddress instances = 0;
	vk::DeviceAddress trace_volumes = 0;
	vk::DeviceAddress trace_bounds = 0;
	vk::DeviceAddress trace_grid = 0;
	vk::DeviceAddress trace_brick_bases = 0;
	vk::DeviceAddress trace_bricks = 0;
};

static_assert(sizeof(VoxelBufferAddresses) == 96, "VoxelBufferAddresses is mirrored by voxel_dda.slang VoxelBuffers");

/// Set 1 binding 0 of every shader importing voxel_dda.slang, one VoxelBufferAddresses per slot
/// @note A slot must not be written while a frame in flight reads it
class VoxelBufferTable {
public:
	enum class Field : uint8_t {
		materials,
		occupancy,
		grids,
		coarse,
		palettes,
		records,
		instances,
		trace_volumes,
		trace_bounds,
		trace_grid,
		trace_brick_bases,
		trace_bricks,
		count
	};

	void create(const VulkanCore& core, uint32_t slots, std::string_view debug_name);

	/// Points binding 0 of @p set at slot @p slot
	void bind(DescriptorWriter& writer, vk::DescriptorSet set, uint32_t slot) const;

	/// Compared by address since a recreated buffer can reuse a destroyed handle value
	void set(uint32_t slot, Field field, vk::Buffer buffer);

	void setStorage(uint32_t slot, const VoxelGpuStorage& storage);

	/// scene_trace.slang buffers of frame @p frame_index, left zero without a trace scene
	void setTrace(uint32_t slot, uint32_t frame_index);

	/// Makes the writes since the last flush visible to the GPU
	void flush(uint32_t slot);

private:
	static constexpr auto k_field_count = static_cast<size_t>(Field::count);

	const VulkanCore* m_core = nullptr;
	std::optional<vma::raii::Buffer> m_buffer;
	vk::DeviceSize m_stride = 0;
	std::byte* m_mapped = nullptr;
	/// What each slot holds, so a compare never reads the write combined mapping
	std::vector<std::array<vk::DeviceAddress, k_field_count>> m_written;
	std::vector<bool> m_dirty;
};

/// Every section of a full upload laid out back to back in one staging buffer
struct VoxelSceneStaging {
	vma::raii::Buffer buffer = nullptr;
	std::array<vk::DeviceSize, VoxelGpuStorage::k_section_count> offsets {};
	std::array<vk::DeviceSize, VoxelGpuStorage::k_section_count> bytes {};
	uint32_t slots = 0;
	bool ok = false;
};

/// Packs the pool straight into staging so a full upload holds no second CPU copy of every brick
/// @note Call under the lock that keeps @p pool still
[[nodiscard]]
auto stageVoxelScene(const VulkanCore& core, const voxel::BrickPool& pool, const voxel::gpu::PackedScene& scene)
    -> VoxelSceneStaging;

class VoxelSceneUpload : public PendingResourceUpload {
public:
	VoxelSceneUpload(std::shared_ptr<VoxelGpuStorage> storage, VoxelSceneStaging staging);

	void build(const VulkanCore& core) override;

	void record(vk::CommandBuffer cmd) override;

	void recordAcquire(sync::BarrierBatch& batch) override;

	auto resource() -> IVulkanResource* override { return m_storage.get(); }

private:
	std::shared_ptr<VoxelGpuStorage> m_storage;

	bool m_released = false;

	VoxelSceneStaging m_staging;
};

}

#include "toast/renderer/voxel/voxel_gpu_storage.hpp"

#include "toast/renderer/core/descriptor_writer.hpp"
#include "toast/renderer/shaders/shader_compiler.hpp"
#include "toast/renderer/voxel/voxel_blas_cache.hpp"
#include "toast/renderer/voxel/voxel_trace_scene.hpp"
#include "toast/renderer/vulkan_renderer.hpp"

#include <deque>
#include <numeric>
#include <toast/voxel/voxel_constants.hpp>

namespace renderer {

namespace {

std::atomic<uint64_t> g_voxel_storage_generation {0};

constexpr std::array<std::string_view, VoxelGpuStorage::k_section_count> k_section_names {
  "Materials", "Occupancy", "Grids", "Coarse", "Palettes", "Records"
};

/// Storage buffers cannot be empty
constexpr vk::DeviceSize k_min_section_bytes = sizeof(uint32_t);

/// Spare room of a quarter of the packed size so blasts patch in place instead of uploading everything again
constexpr uint32_t k_slot_headroom_divisor = 4;
constexpr uint32_t k_min_slot_headroom = 512;

/// Spare bytes past the packed grids coarse palettes and records for volumes that spawn later
constexpr std::array<vk::DeviceSize, 4> k_min_append_headroom {128 * 1024, 8 * 1024, 128 * 1024, 32 * 1024};

auto createSectionBuffer(const VulkanCore& core, vk::DeviceSize size, std::string_view name) -> vma::raii::Buffer {
	// The async compute family reads them for debris collision :3
	std::array<uint32_t, 3> family_indices {};
	uint32_t family_count = 0;
	for (const uint32_t family :
	     {core.getGraphicsQueueFamilyIndex(), core.getTransferQueueFamilyIndex(), core.asyncCompute().queueFamilyIndex()}) {
		if (std::find(family_indices.begin(), family_indices.begin() + family_count, family) ==
		    family_indices.begin() + family_count) {
			family_indices[family_count++] = family;
		}
	}
	const bool concurrent = family_count > 1;

	vk::BufferCreateInfo buffer_ci {};
	buffer_ci.size = size;
	// Shaders reach the sections through VoxelBufferTable addresses and debris collision through storage descriptors
	buffer_ci.usage = vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst |
	                  vk::BufferUsageFlagBits::eShaderDeviceAddress;
	if (concurrent) {
		buffer_ci.sharingMode = vk::SharingMode::eConcurrent;
		buffer_ci.queueFamilyIndexCount = family_count;
		buffer_ci.pQueueFamilyIndices = family_indices.data();
	} else {
		buffer_ci.sharingMode = vk::SharingMode::eExclusive;
	}

	vma::AllocationCreateInfo alloc_ci {};
	alloc_ci.usage = vma::MemoryUsage::eAutoPreferDevice;
	vma::raii::Buffer buffer = core.getAllocator().createBuffer(buffer_ci, alloc_ci);
	setDebugName(core, *buffer, std::format("VoxelGpuStorage {}", name));
	return buffer;
}

auto createStagingBuffer(const VulkanCore& core, vk::DeviceSize size) -> vma::raii::Buffer {
	vk::BufferCreateInfo staging_ci {};
	staging_ci.size = size;
	staging_ci.usage = vk::BufferUsageFlagBits::eTransferSrc;
	staging_ci.sharingMode = vk::SharingMode::eExclusive;

	vma::AllocationCreateInfo staging_alloc {};
	staging_alloc.usage = vma::MemoryUsage::eAuto;
	staging_alloc.flags = vma::AllocationCreateFlagBits::eMapped | vma::AllocationCreateFlagBits::eHostAccessSequentialWrite |
	                      vma::AllocationCreateFlagBits::eHostAccessAllowTransferInstead;

	vma::raii::Buffer staging = core.getAllocator().createBuffer(staging_ci, staging_alloc);
	setDebugName(core, *staging, "VoxelGpuStorage Staging");
	return staging;
}

}

/// Section buffers shared by every version patched in place since the last full upload
class VoxelGpuSections {
public:
	std::array<std::optional<vma::raii::Buffer>, VoxelGpuStorage::k_section_count> buffers;
	std::array<vk::DeviceSize, VoxelGpuStorage::k_section_count> sizes {};

	uint32_t slot_capacity = 0;

	auto queuePatch(const VulkanCore& core, const voxel::gpu::ScenePatch& patch) -> std::optional<uint64_t>;
	void recordPending(vk::CommandBuffer cmd, uint64_t up_to, std::vector<std::shared_ptr<void>>& retired);

private:
	/// Every section in VoxelGpuStorage::Section order
	static constexpr size_t k_patched_sections = VoxelGpuStorage::k_section_count;

	struct Patch {
		uint64_t sequence = 0;
		std::shared_ptr<vma::raii::Buffer> staging;
		std::array<std::vector<vk::BufferCopy>, k_patched_sections> regions;
	};

	std::mutex m_mutex;
	std::deque<Patch> m_pending;
	uint64_t m_next_sequence = 0;
};

auto VoxelGpuSections::queuePatch(const VulkanCore& core, const voxel::gpu::ScenePatch& patch) -> std::optional<uint64_t> {
	ZoneScoped;
	using Section = VoxelGpuStorage::Section;
	const auto fits = [this](Section section, vk::DeviceSize bytes) { return bytes <= sizes[static_cast<size_t>(section)]; };
	if (patch.pool_slots > slot_capacity || !fits(Section::grids, vk::DeviceSize {patch.grid_words} * sizeof(uint32_t)) ||
	    !fits(Section::coarse, vk::DeviceSize {patch.coarse_words} * sizeof(uint32_t)) ||
	    !fits(Section::palettes, vk::DeviceSize {patch.palette_words} * sizeof(uint32_t)) ||
	    !fits(Section::records, vk::DeviceSize {patch.record_count} * sizeof(voxel::gpu::VolumeRecord))) {
		return std::nullopt;
	}

	const std::array<const voxel::gpu::PatchSection*, k_patched_sections> sections {
	  &patch.materials, &patch.occupancy, &patch.grids, &patch.coarse, &patch.palettes, &patch.records
	};

	Patch staged;
	vk::DeviceSize total = 0;
	std::array<vk::DeviceSize, k_patched_sections> offsets {};
	for (size_t i = 0; i < sections.size(); ++i) {
		offsets[i] = total;
		total += sections[i]->words.size() * sizeof(uint32_t);
		for (const voxel::gpu::PatchRun& run : sections[i]->runs) {
			staged.regions[i].emplace_back(
			    offsets[i] + (vk::DeviceSize {run.src} * sizeof(uint32_t)),
			    vk::DeviceSize {run.dst} * sizeof(uint32_t),
			    vk::DeviceSize {run.count} * sizeof(uint32_t)
			);
		}
	}

	if (total > 0) {
		try {
			staged.staging = std::make_shared<vma::raii::Buffer>(createStagingBuffer(core, total));
		} catch (const std::exception& e) {
			TOAST_WARN("Render", "Voxel patch staging failed to allocate, uploading the whole scene instead: {}", e.what());
			return std::nullopt;
		}
		auto* mapped = static_cast<uint8_t*>(staged.staging->getAllocation().getInfo().pMappedData);
		if (mapped == nullptr) {
			return std::nullopt;
		}
		for (size_t i = 0; i < sections.size(); ++i) {
			if (!sections[i]->words.empty()) {
				std::memcpy(mapped + offsets[i], sections[i]->words.data(), sections[i]->words.size() * sizeof(uint32_t));
			}
		}
	}

	const std::lock_guard lock(m_mutex);
	staged.sequence = ++m_next_sequence;
	const uint64_t sequence = staged.sequence;
	m_pending.push_back(std::move(staged));
	return sequence;
}

void VoxelGpuSections::recordPending(vk::CommandBuffer cmd, uint64_t up_to, std::vector<std::shared_ptr<void>>& retired) {
	std::vector<Patch> ready;
	{
		const std::lock_guard lock(m_mutex);
		while (!m_pending.empty() && m_pending.front().sequence <= up_to) {
			ready.push_back(std::move(m_pending.front()));
			m_pending.pop_front();
		}
	}
	if (ready.empty()) {
		return;
	}
	ZoneScoped;

	// Frames already submitted may still read the sections and later patches may rewrite the same words
	sync::BarrierBatch barriers;
	for (const Patch& patch : ready) {
		barriers.memory(sync::Usage::general, sync::Usage::transfer_dst);
		barriers.flush(cmd);
		for (size_t i = 0; i < k_patched_sections; ++i) {
			const auto& target = buffers[i];
			if (patch.staging != nullptr && !patch.regions[i].empty() && target.has_value()) {
				cmd.copyBuffer(**patch.staging, **target, patch.regions[i]);
			}
		}
		if (patch.staging != nullptr) {
			retired.push_back(patch.staging);
		}
	}
	barriers.memory(sync::Usage::transfer_dst, sync::Usage::general);
	barriers.flush(cmd);
}

namespace {

auto firstRecordOf(const std::vector<uint64_t>& node_rids) -> std::vector<std::pair<uint64_t, uint32_t>> {
	std::vector<std::pair<uint64_t, uint32_t>> records;
	records.reserve(node_rids.size());
	for (uint32_t record = 0; record < node_rids.size(); ++record) {
		records.emplace_back(node_rids[record], record);
	}
	std::ranges::sort(records);
	return records;
}

}

VoxelGpuStorage::VoxelGpuStorage(std::vector<uint64_t> node_rids, std::vector<glm::uvec3> brick_dims)
    : m_node_rids(std::move(node_rids)),
      m_record_of(firstRecordOf(m_node_rids)),
      m_brick_dims(std::move(brick_dims)),
      m_sections(std::make_shared<VoxelGpuSections>()),
      m_generation(g_voxel_storage_generation.fetch_add(1, std::memory_order_relaxed) + 1) { }

VoxelGpuStorage::VoxelGpuStorage(
    std::vector<uint64_t> node_rids, std::vector<glm::uvec3> brick_dims, const VoxelGpuStorage& previous, uint64_t patch_sequence
)
    : m_node_rids(std::move(node_rids)),
      m_record_of(firstRecordOf(m_node_rids)),
      m_brick_dims(std::move(brick_dims)),
      m_sections(previous.m_sections),
      m_patch_sequence(patch_sequence),
      m_generation(g_voxel_storage_generation.fetch_add(1, std::memory_order_relaxed) + 1) {
	markReady();
}

auto VoxelGpuStorage::queuePatch(const VulkanCore& core, const voxel::gpu::ScenePatch& patch) const -> std::optional<uint64_t> {
	return isReady() ? m_sections->queuePatch(core, patch) : std::nullopt;
}

void VoxelGpuStorage::recordPendingPatches(vk::CommandBuffer cmd, std::vector<std::shared_ptr<void>>& retired) const {
	if (m_patch_sequence != 0) {
		m_sections->recordPending(cmd, m_patch_sequence, retired);
	}
}

auto makeVoxelInstance(
    const glm::mat4& model, const glm::mat4& inverse_model, const glm::mat4& previous_model, bool has_previous,
    uint32_t record_index
) -> VoxelInstanceGpu {
	const glm::mat4 voxel_scale = glm::scale(glm::mat4(1.0f), glm::vec3(voxel::k_voxel_size));
	return {
	  .voxel_to_world = model * voxel_scale,
	  .world_to_voxel = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f / voxel::k_voxel_size)) * inverse_model,
	  .previous_voxel_to_world = previous_model * voxel_scale,
	  .record_index = record_index,
	  .flags = has_previous ? 0u : k_voxel_instance_no_motion,
	};
}

void VoxelBufferTable::create(const VulkanCore& core, uint32_t slots, std::string_view debug_name) {
	m_core = &core;
	const vk::DeviceSize alignment = core.getPhysicalDevice().getProperties().limits.minUniformBufferOffsetAlignment;
	m_stride = (sizeof(VoxelBufferAddresses) + alignment - 1) / alignment * alignment;

	vk::BufferCreateInfo buffer_ci {};
	buffer_ci.size = m_stride * std::max(slots, 1u);
	buffer_ci.usage = vk::BufferUsageFlagBits::eUniformBuffer;
	vma::AllocationCreateInfo alloc_ci {};
	alloc_ci.usage = vma::MemoryUsage::eAutoPreferDevice;
	alloc_ci.flags = vma::AllocationCreateFlagBits::eMapped | vma::AllocationCreateFlagBits::eHostAccessSequentialWrite;
	m_buffer.emplace(core.getAllocator().createBuffer(buffer_ci, alloc_ci));
	setDebugName(core, **m_buffer, std::format("{} VoxelBuffers", debug_name));
	m_mapped = static_cast<std::byte*>(m_buffer->getAllocation().getInfo().pMappedData);

	m_written.assign(slots, {});
	m_dirty.assign(slots, true);
	for (uint32_t slot = 0; slot < slots; ++slot) {
		*reinterpret_cast<VoxelBufferAddresses*>(m_mapped + (m_stride * slot)) = {};
	}
}

void VoxelBufferTable::bind(DescriptorWriter& writer, vk::DescriptorSet set, uint32_t slot) const {
	writer.buffer(set, 0, vk::DescriptorType::eUniformBuffer, **m_buffer, sizeof(VoxelBufferAddresses), m_stride * slot);
}

void VoxelBufferTable::set(uint32_t slot, Field field, vk::Buffer buffer) {
	const auto index = static_cast<size_t>(field);
	const vk::DeviceAddress address = buffer ? m_core->getBufferAddress(buffer) : 0;
	if (m_written[slot][index] == address) {
		return;
	}
	m_written[slot][index] = address;
	reinterpret_cast<vk::DeviceAddress*>(m_mapped + (m_stride * slot))[index] = address;
	m_dirty[slot] = true;
}

void VoxelBufferTable::setStorage(uint32_t slot, const VoxelGpuStorage& storage) {
	using Section = VoxelGpuStorage::Section;
	set(slot, Field::materials, storage.buffer(Section::materials));
	set(slot, Field::occupancy, storage.buffer(Section::occupancy));
	set(slot, Field::grids, storage.buffer(Section::grids));
	set(slot, Field::coarse, storage.buffer(Section::coarse));
	set(slot, Field::palettes, storage.buffer(Section::palettes));
	set(slot, Field::records, storage.buffer(Section::records));
}

void VoxelBufferTable::setTrace(uint32_t slot, uint32_t frame_index) {
	const VoxelTraceScene* trace = VulkanRenderer::instance->voxelTraceScene();
	if (trace == nullptr) {
		return;
	}
	set(slot, Field::trace_volumes, trace->volumeBuffer(frame_index));
	set(slot, Field::trace_bounds, trace->boundsBuffer(frame_index));
	set(slot, Field::trace_grid, trace->gridBuffer(frame_index));
	if (ShaderCompiler::isRayQueryAvailable()) {
		const VoxelBlasCache* bricks = VulkanRenderer::instance->voxelBlasCache();
		set(slot, Field::trace_brick_bases, trace->brickBaseBuffer(frame_index));
		set(slot, Field::trace_bricks, bricks != nullptr ? bricks->poolBuffer() : trace->brickBaseBuffer(frame_index));
	}
}

void VoxelBufferTable::flush(uint32_t slot) {
	if (!m_dirty[slot]) {
		return;
	}
	m_dirty[slot] = false;
	m_buffer->getAllocation().flush(m_stride * slot, sizeof(VoxelBufferAddresses));
}

auto VoxelGpuStorage::recordIndexOf(uint64_t node_rid) const -> std::optional<uint32_t> {
	const auto found = std::ranges::lower_bound(m_record_of, std::pair {node_rid, uint32_t {0}});
	if (found == m_record_of.end() || found->first != node_rid) {
		return std::nullopt;
	}
	return found->second;
}

auto VoxelGpuStorage::buffer(Section section) const -> vk::Buffer {
	const auto& slot = m_sections->buffers[static_cast<size_t>(section)];
	return slot.has_value() ? **slot : vk::Buffer {};
}

auto VoxelGpuStorage::size(Section section) const -> vk::DeviceSize {
	return m_sections->sizes[static_cast<size_t>(section)];
}

auto stageVoxelScene(const VulkanCore& core, const voxel::BrickPool& pool, const voxel::gpu::PackedScene& scene)
    -> VoxelSceneStaging {
	ZoneScoped;
	VoxelSceneStaging out;
	out.slots = voxel::gpu::packedPoolSlots(pool);
	out.bytes = {
	  vk::DeviceSize {out.slots} * voxel::gpu::k_material_words_per_brick * sizeof(uint32_t),
	  vk::DeviceSize {out.slots} * voxel::gpu::k_occupancy_words_per_brick * sizeof(uint32_t),
	  scene.grids.size() * sizeof(uint32_t),
	  scene.coarse.size() * sizeof(uint32_t),
	  scene.palettes.size() * sizeof(uint32_t),
	  scene.records.size() * sizeof(voxel::gpu::VolumeRecord),
	};
	// The pool sections are packed in place, the rest are copied
	const std::array<const void*, VoxelGpuStorage::k_section_count> sources {
	  nullptr, nullptr, scene.grids.data(), scene.coarse.data(), scene.palettes.data(), scene.records.data()
	};

	vk::DeviceSize total = 0;
	for (size_t i = 0; i < out.bytes.size(); ++i) {
		out.offsets[i] = total;
		total += out.bytes[i];
	}
	if (total == 0) {
		out.ok = true;
		return out;
	}

	try {
		out.buffer = createStagingBuffer(core, total);
	} catch (const std::exception& e) {
		TOAST_ERROR("Render", "Voxel scene upload failed to allocate: {}", e.what());
		return out;
	}
	auto* mapped = static_cast<uint8_t*>(out.buffer.getAllocation().getInfo().pMappedData);
	if (mapped == nullptr) {
		TOAST_ERROR("Render", "Voxel staging buffer is not mapped; the voxel scene is not uploaded");
		return out;
	}

	voxel::gpu::packPoolInto(
	    pool, out.slots, reinterpret_cast<uint32_t*>(mapped + out.offsets[0]), reinterpret_cast<uint32_t*>(mapped + out.offsets[1])
	);
	for (size_t i = 2; i < sources.size(); ++i) {
		if (out.bytes[i] > 0) {
			std::memcpy(mapped + out.offsets[i], sources[i], out.bytes[i]);
		}
	}
	out.ok = true;
	return out;
}

VoxelSceneUpload::VoxelSceneUpload(std::shared_ptr<VoxelGpuStorage> storage, VoxelSceneStaging staging)
    : m_storage(std::move(storage)),
      m_staging(std::move(staging)) {
	host_bytes = m_staging.ok ? std::accumulate(m_staging.bytes.begin(), m_staging.bytes.end(), vk::DeviceSize {0}) : 0;
}

void VoxelSceneUpload::build(const VulkanCore& core) {
	ZoneScoped;
	m_storage->markUploading();
	if (!m_staging.ok) {
		m_storage->markFailed(IVulkanResource::UploadState::failed_gpu);
		return;
	}

	VoxelGpuSections& sections = *m_storage->m_sections;
	const std::array<vk::DeviceSize, VoxelGpuStorage::k_section_count>& bytes = m_staging.bytes;

	// Spare room so later carves and spawns patch in place
	const uint32_t slots = m_staging.slots;
	sections.slot_capacity = slots + std::max(slots / k_slot_headroom_divisor, k_min_slot_headroom);
	const std::array<vk::DeviceSize, VoxelGpuStorage::k_section_count> capacities {
	  vk::DeviceSize {sections.slot_capacity} * voxel::gpu::k_material_words_per_brick * sizeof(uint32_t),
	  vk::DeviceSize {sections.slot_capacity} * voxel::gpu::k_occupancy_words_per_brick * sizeof(uint32_t),
	  bytes[2] + std::max(bytes[2] / k_slot_headroom_divisor, k_min_append_headroom[0]),
	  bytes[3] + std::max(bytes[3] / k_slot_headroom_divisor, k_min_append_headroom[1]),
	  bytes[4] + std::max(bytes[4] / k_slot_headroom_divisor, k_min_append_headroom[2]),
	  bytes[5] + std::max(bytes[5] / k_slot_headroom_divisor, k_min_append_headroom[3]),
	};

	try {
		for (size_t i = 0; i < capacities.size(); ++i) {
			sections.sizes[i] = std::max(capacities[i], k_min_section_bytes);
			sections.buffers[i].emplace(createSectionBuffer(core, sections.sizes[i], k_section_names[i]));
		}
	} catch (const std::exception& e) {
		TOAST_ERROR("Render", "Voxel scene upload failed to allocate: {}", e.what());
		m_storage->markFailed(IVulkanResource::UploadState::failed_gpu);
		return;
	}
}

namespace {

/// eConcurrent sections so the hand off is visibility only. General since shaders copies and patches all read them
auto voxelHandoff(sync::QueueHandoff handoff) -> sync::QueueHandoff {
	handoff.exclusive = false;
	return handoff;
}

void releaseSections(sync::BarrierBatch& batch, const VoxelGpuStorage& storage, const sync::QueueHandoff& handoff) {
	for (size_t i = 0; i < VoxelGpuStorage::k_section_count; ++i) {
		batch.release(
		    storage.buffer(static_cast<VoxelGpuStorage::Section>(i)),
		    sync::Usage::transfer_dst,
		    sync::Usage::general,
		    voxelHandoff(handoff)
		);
	}
}

void acquireSections(sync::BarrierBatch& batch, const VoxelGpuStorage& storage, const sync::QueueHandoff& handoff) {
	for (size_t i = 0; i < VoxelGpuStorage::k_section_count; ++i) {
		batch.acquire(storage.buffer(static_cast<VoxelGpuStorage::Section>(i)), sync::Usage::general, voxelHandoff(handoff));
	}
}

}

void VoxelSceneUpload::record(vk::CommandBuffer cmd) {
	ZoneScoped;
	if (m_storage->hasFailed()) {
		return;
	}

	const VoxelGpuSections& sections = *m_storage->m_sections;
	for (size_t i = 0; i < VoxelGpuStorage::k_section_count; ++i) {
		if (m_staging.bytes[i] == 0 || !sections.buffers[i].has_value()) {
			continue;
		}
		cmd.copyBuffer(*m_staging.buffer, **sections.buffers[i], vk::BufferCopy(m_staging.offsets[i], 0, m_staging.bytes[i]));
	}

	sync::BarrierBatch barriers;
	releaseSections(barriers, *m_storage, m_handoff);
	barriers.flush(cmd);
	m_released = true;
}

void VoxelSceneUpload::recordAcquire(sync::BarrierBatch& batch) {
	if (m_released && !m_storage->hasFailed()) {
		acquireSections(batch, *m_storage, m_handoff);
	}
}

}

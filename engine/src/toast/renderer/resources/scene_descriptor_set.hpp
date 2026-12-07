/**
 * @file scene_descriptor_set.hpp
 * @author dario
 * @date 29/08/2026
 */

#pragma once

#include "toast/renderer/core/descriptor_cache.hpp"
#include "toast/renderer/core/vulkan_common.hpp"
#include "toast/renderer/shaders/shader_reflection.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace renderer {
class VulkanCore;
class DescriptorWriter;

class SceneDescriptorSets {
public:
	void create(const VulkanCore& core, const ShaderReflection& reflection, vk::DescriptorSetLayout layout, std::string_view owner);

	/// Call before the bind, also follows the voxel detail library
	void updateTlas(uint32_t frame_index);

	[[nodiscard]]
	auto get(uint32_t frame_index) const -> vk::DescriptorSet {
		return frame_index < m_sets.size() ? *m_sets[frame_index] : vk::DescriptorSet {};
	}

	[[nodiscard]]
	auto empty() const noexcept -> bool {
		return m_sets.empty();
	}

private:
	const VulkanCore* m_core = nullptr;
	std::string m_owner;

	std::vector<vk::raii::DescriptorSet> m_sets;

	/// Reads gPunctualShadowDepths without the comparison the shadow sampler does
	vk::raii::Sampler m_shadow_depth_sampler = nullptr;

	std::optional<uint32_t> m_scene_binding;

	std::optional<uint32_t> m_detail_binding;
	DescriptorCache<vk::ImageView> m_bound_detail;

	std::optional<uint32_t> m_clip_frame_binding;
	std::optional<uint32_t> m_clip_radiance_binding;
	std::optional<uint32_t> m_clip_material_binding;
	std::optional<uint32_t> m_clip_ambient_binding;
	DescriptorCache<std::array<vk::ImageView, 2>> m_bound_clip;

	struct ProbeBinding {
		uint32_t binding = 0;
		uint32_t count = 1;
		bool irradiance = false;
	};

	static void writeProbes(DescriptorWriter& writer, vk::DescriptorSet set, const ProbeBinding& binding);
	std::optional<ProbeBinding> m_probe_maps_binding;
	std::optional<ProbeBinding> m_probe_irradiance_binding;
	/// Keyed by ReflectionProbePass::viewGeneration since a recreated cube can reuse the destroyed view's handle value
	DescriptorCache<uint64_t> m_bound_probes;

	/// Handle plus generation since a recreated structure can reuse a destroyed handle value
	DescriptorCache<std::pair<vk::AccelerationStructureKHR, uint64_t>> m_bound_tlas;
};

}

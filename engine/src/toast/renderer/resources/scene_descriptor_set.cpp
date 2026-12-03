#include "toast/renderer/resources/scene_descriptor_set.hpp"

#include "toast/renderer/core/descriptor_writer.hpp"
#include "toast/renderer/passes/lighting/cluster_lighting_pass.hpp"
#include "toast/renderer/passes/lighting/environment_pass.hpp"
#include "toast/renderer/passes/lighting/gi_clipmap_pass.hpp"
#include "toast/renderer/passes/lighting/reflection_probe_pass.hpp"
#include "toast/renderer/passes/lighting/shadow_pass.hpp"
#include "toast/renderer/raytracing/ray_tracing_scene.hpp"
#include "toast/renderer/vulkan_renderer.hpp"

namespace renderer {

void SceneDescriptorSets::writeProbes(DescriptorWriter& writer, vk::DescriptorSet set, const ProbeBinding& binding) {
	const auto* probes = VulkanRenderer::instance->getReflectionProbePass();
	std::vector<vk::DescriptorImageInfo> infos;
	infos.reserve(binding.count);
	for (uint32_t probe = 0; probe < binding.count; ++probe) {
		vk::ImageView view;
		if (probes != nullptr) {
			view = binding.irradiance ? probes->getProbeIrradianceView(probe) : probes->getProbeView(probe);
		}
		infos.emplace_back(
		    probes != nullptr ? probes->getSampler() : VulkanRenderer::instance->getDefaultSampler(),
		    view ? view : VulkanRenderer::instance->getDefaultCubeView(),
		    vk::ImageLayout::eShaderReadOnlyOptimal
		);
	}
	writer.imageArray(set, binding.binding, vk::DescriptorType::eCombinedImageSampler, infos);
}

void SceneDescriptorSets::create(
    const VulkanCore& core, const ShaderReflection& reflection, vk::DescriptorSetLayout layout, std::string_view owner
) {
	ZoneScoped;
	m_core = &core;
	m_owner = owner;

	const auto& device = core.getDevice();
	const vk::DescriptorPool pool = VulkanRenderer::instance->getDescriptorPoolHandle();
	const auto* cluster_lighting = VulkanRenderer::instance->getClusterLightingPass();

	m_sets.clear();
	m_sets.reserve(VulkanRenderer::k_frames_in_flight);
	m_scene_binding.reset();
	m_bound_tlas.resize(VulkanRenderer::k_frames_in_flight);
	m_detail_binding.reset();
	m_clip_frame_binding.reset();
	m_clip_radiance_binding.reset();
	m_clip_material_binding.reset();
	m_clip_ambient_binding.reset();
	m_bound_clip.resize(VulkanRenderer::k_frames_in_flight);
	m_bound_detail.resize(VulkanRenderer::k_frames_in_flight);
	m_probe_maps_binding.reset();
	m_probe_irradiance_binding.reset();
	m_bound_probes.resize(VulkanRenderer::k_frames_in_flight);
	if (const auto* probes = VulkanRenderer::instance->getReflectionProbePass(); probes != nullptr) {
		// The views written below are current, so updateTlas skips them until a probe is recreated
		for (uint32_t i = 0; i < VulkanRenderer::k_frames_in_flight; ++i) {
			(void)m_bound_probes.update(i, probes->viewGeneration());
		}
	}

	for (uint32_t i = 0; i < VulkanRenderer::k_frames_in_flight; ++i) {
		const vk::DescriptorSetAllocateInfo alloc_info(pool, 1, &layout);
		auto allocated = device.allocateDescriptorSets(alloc_info);
		m_sets.push_back(std::move(allocated[0]));
		setDebugName(core, *m_sets[i], std::format("{} SceneSet[{}]", m_owner, i));

		const auto* frame_res = VulkanRenderer::instance->getFrameUBORes(i);
		if (!frame_res->gpu_buffer.has_value()) {
			TOAST_CRITICAL("Render", "Frame UBO buffer missing for frame {}", i);
			continue;
		}

		DescriptorWriter writer;

		for (const auto& binding : reflection.bindings) {
			if (binding.set != 0) {
				continue;
			}

			const bool is_irradiance = binding.name == "gIrradianceMap";
			if (is_irradiance || binding.name == "gPrefilteredEnv") {
				const auto* environment = VulkanRenderer::instance->getEnvironmentPass();
				vk::ImageView view;
				if (environment != nullptr) {
					view = is_irradiance ? environment->getIrradianceView() : environment->getPrefilteredView();
				}

				if (!view && i == 0) {
					TOAST_WARN(
					    "Render", "'{}' bound the black fallback cubemap to {} - no environment lighting here", m_owner, binding.name
					);
				}

				writer.image(
				    *m_sets[i],
				    binding.binding,
				    vk::DescriptorType::eCombinedImageSampler,
				    environment != nullptr ? environment->getSampler() : VulkanRenderer::instance->getDefaultSampler(),
				    view ? view : VulkanRenderer::instance->getDefaultCubeView(),
				    vk::ImageLayout::eShaderReadOnlyOptimal
				);
				continue;
			}

			// Written by updateTlas since the clipmap pass and its levels may not exist yet
			if (binding.name == "gGiClipFrame") {
				m_clip_frame_binding = binding.binding;
				continue;
			}
			if (binding.name == "gGiClipRadiance") {
				m_clip_radiance_binding = binding.binding;
				continue;
			}
			if (binding.name == "gGiClipOpacity") {
				m_clip_material_binding = binding.binding;
				continue;
			}
			if (binding.name == "gGiClipAmbient") {
				m_clip_ambient_binding = binding.binding;
				continue;
			}

			if (binding.name == "gVoxelDetail") {
				const vk::ImageView detail = VulkanRenderer::instance->voxelDetailView();
				writer.image(
				    *m_sets[i],
				    binding.binding,
				    vk::DescriptorType::eCombinedImageSampler,
				    VulkanRenderer::instance->voxelDetailSampler(),
				    detail,
				    vk::ImageLayout::eShaderReadOnlyOptimal
				);
				m_detail_binding = binding.binding;
				continue;
			}

			const bool is_probe_irradiance = binding.name == "gProbeIrradiance";
			if (binding.name == "gProbeMaps" || is_probe_irradiance) {
				ProbeBinding& probe_binding = is_probe_irradiance ? m_probe_irradiance_binding.emplace(ProbeBinding {})
				                                                  : m_probe_maps_binding.emplace(ProbeBinding {});
				probe_binding = {binding.binding, std::max(binding.count, 1U), is_probe_irradiance};
				writeProbes(writer, *m_sets[i], probe_binding);
				continue;
			}

			if (binding.name == "gPunctualShadowDepths") {
				if (!*m_shadow_depth_sampler) {
					m_shadow_depth_sampler = vk::raii::Sampler(device, nearestClampSamplerInfo());
				}
				const auto* shadow_pass = VulkanRenderer::instance->getShadowPass();
				const vk::ImageView view = shadow_pass != nullptr ? shadow_pass->getPunctualMapView(i) : vk::ImageView {};
				writer.image(
				    *m_sets[i],
				    binding.binding,
				    vk::DescriptorType::eCombinedImageSampler,
				    *m_shadow_depth_sampler,
				    view ? view : VulkanRenderer::instance->getDefaultShadowMapView(),
				    vk::ImageLayout::eShaderReadOnlyOptimal
				);
				continue;
			}

			const bool is_cascade_map = binding.name == "gShadowMap";
			if (is_cascade_map || binding.name == "gPunctualShadowMaps") {
				const auto* shadow_pass = VulkanRenderer::instance->getShadowPass();
				vk::ImageView view;
				if (shadow_pass != nullptr) {
					view = is_cascade_map ? shadow_pass->getCascadeMapView(i) : shadow_pass->getPunctualMapView(i);
				}

				const bool has_map = static_cast<bool>(view);
				writer.image(
				    *m_sets[i],
				    binding.binding,
				    vk::DescriptorType::eCombinedImageSampler,
				    has_map && shadow_pass != nullptr ? shadow_pass->getShadowSampler()
						                                  : VulkanRenderer::instance->getDefaultShadowSampler(),
				    has_map ? view : VulkanRenderer::instance->getDefaultShadowMapView(),
				    vk::ImageLayout::eShaderReadOnlyOptimal
				);
				continue;
			}

			// Never written without ray query which is legal because the layout marks it partially bound
			if (binding.name == "gScene") {
				m_scene_binding = binding.binding;
				continue;
			}

			vk::Buffer buffer;
			vk::DeviceSize size = VK_WHOLE_SIZE;
			vk::DescriptorType descriptor_type = vk::DescriptorType::eUniformBuffer;

			if (binding.name == "gCamera") {
				buffer = **frame_res->gpu_buffer;
				size = sizeof(FrameUBO);
			} else if (cluster_lighting != nullptr && binding.name == "gClusterParams") {
				buffer = cluster_lighting->getClusterParamsBuffer(i);
			} else if (cluster_lighting != nullptr && binding.name == "gLights") {
				buffer = cluster_lighting->getLightsBuffer(i);
				descriptor_type = vk::DescriptorType::eStorageBuffer;
			} else if (cluster_lighting != nullptr && binding.name == "gClusterLightGrid") {
				buffer = cluster_lighting->getClusterLightGridBuffer(i);
				descriptor_type = vk::DescriptorType::eStorageBuffer;
			} else if (cluster_lighting != nullptr && binding.name == "gLightIndexList") {
				buffer = cluster_lighting->getLightIndexListBuffer(i);
				descriptor_type = vk::DescriptorType::eStorageBuffer;
			} else if (binding.name == "gJointMatrices") {
				buffer = VulkanRenderer::instance->getJointMatrixBuffer(i);
				size = sizeof(glm::mat4) * k_max_joint_matrices;
				descriptor_type = vk::DescriptorType::eStorageBuffer;
			} else if (binding.name == "gInstances") {
				buffer = VulkanRenderer::instance->getInstanceBuffer(i);
				size = sizeof(InstanceData) * k_max_instances;
				descriptor_type = vk::DescriptorType::eStorageBuffer;
			} else if (binding.name == "gFogVolumes") {
				buffer = VulkanRenderer::instance->getFogVolumeBuffer(i);
				descriptor_type = vk::DescriptorType::eStorageBuffer;
			} else if (binding.name == "gBlueNoise") {
				buffer = VulkanRenderer::instance->getBlueNoiseBuffer();
				descriptor_type = vk::DescriptorType::eStorageBuffer;
			} else if (binding.name == "gIrradianceSH") {
				if (auto* probes = VulkanRenderer::instance->getReflectionProbePassMutable(); probes != nullptr) {
					buffer = probes->getShBuffer();
				}
				descriptor_type = vk::DescriptorType::eStorageBuffer;
			} else {
				TOAST_WARN("Render", "'{}': unrecognized scene-set binding '{}', leaving unbound", m_owner, binding.name);
				continue;
			}

			writer.buffer(*m_sets[i], binding.binding, descriptor_type, buffer, size);
		}

		writer.flush(device);
	}
}

void SceneDescriptorSets::updateTlas(uint32_t frame_index) {
	ZoneScoped;
	if (m_core != nullptr && m_detail_binding.has_value() && frame_index < m_bound_detail.size()) {
		const vk::ImageView detail = VulkanRenderer::instance->voxelDetailView();
		if (m_bound_detail.update(frame_index, detail)) {
			DescriptorWriter writer;
			writer.image(
			    *m_sets[frame_index],
			    *m_detail_binding,
			    vk::DescriptorType::eCombinedImageSampler,
			    VulkanRenderer::instance->voxelDetailSampler(),
			    detail,
			    vk::ImageLayout::eShaderReadOnlyOptimal
			);
			writer.flush(m_core->getDevice());
		}
	}
	// A probe resize destroys the cube view this set still points at, and sampling it loses the device
	const auto* probes = VulkanRenderer::instance->getReflectionProbePass();
	const bool wants_probes = m_probe_maps_binding.has_value() || m_probe_irradiance_binding.has_value();
	if (m_core != nullptr && probes != nullptr && wants_probes && frame_index < m_bound_probes.size() &&
	    m_bound_probes.update(frame_index, probes->viewGeneration())) {
		DescriptorWriter writer;
		for (const auto& probe_binding : {m_probe_maps_binding, m_probe_irradiance_binding}) {
			if (probe_binding.has_value()) {
				writeProbes(writer, *m_sets[frame_index], *probe_binding);
			}
		}
		writer.flush(m_core->getDevice());
	}

	const auto* clipmap = VulkanRenderer::instance->giClipmapPass();
	const bool wants_clip = m_clip_frame_binding.has_value() || m_clip_radiance_binding.has_value() ||
	                        m_clip_material_binding.has_value() || m_clip_ambient_binding.has_value();
	if (m_core != nullptr && clipmap != nullptr && wants_clip && frame_index < m_bound_clip.size()) {
		const auto radiance = clipmap->radianceViews();
		const auto material = clipmap->opacityViews();
		if (m_bound_clip.update(frame_index, std::array {radiance[0], material[0]})) {
			constexpr auto sampled = vk::DescriptorType::eCombinedImageSampler;
			constexpr auto read = vk::ImageLayout::eShaderReadOnlyOptimal;
			DescriptorWriter writer;
			if (m_clip_frame_binding.has_value()) {
				writer.buffer(*m_sets[frame_index], *m_clip_frame_binding, vk::DescriptorType::eStorageBuffer, clipmap->publishedFrame());
			}
			if (m_clip_radiance_binding.has_value()) {
				std::vector<vk::DescriptorImageInfo> infos;
				infos.reserve(radiance.size());
				for (const vk::ImageView view : radiance) {
					infos.emplace_back(clipmap->radianceSampler(), view, read);
				}
				writer.imageArray(*m_sets[frame_index], *m_clip_radiance_binding, sampled, infos);
			}
			if (m_clip_material_binding.has_value()) {
				std::vector<vk::DescriptorImageInfo> infos;
				infos.reserve(material.size());
				for (const vk::ImageView view : material) {
					infos.emplace_back(clipmap->radianceSampler(), view, read);
				}
				writer.imageArray(*m_sets[frame_index], *m_clip_material_binding, sampled, infos);
			}
			if (m_clip_ambient_binding.has_value()) {
				std::vector<vk::DescriptorImageInfo> infos;
				for (const vk::ImageView view : clipmap->ambientViews()) {
					infos.emplace_back(clipmap->radianceSampler(), view, read);
				}
				writer.imageArray(*m_sets[frame_index], *m_clip_ambient_binding, sampled, infos);
			}
			writer.flush(m_core->getDevice());
		}
	}
	if (m_core == nullptr || !m_scene_binding.has_value() || frame_index >= m_bound_tlas.size()) {
		return;
	}

	const auto* scene = VulkanRenderer::instance->getRayTracingScene();
	const vk::AccelerationStructureKHR tlas = scene != nullptr ? scene->getAccelerationStructure(frame_index) : nullptr;
	const std::pair bound {tlas, scene != nullptr ? scene->getAccelerationStructureGeneration(frame_index) : 0};

	// A descriptor cannot be written with a null structure
	if (!tlas || !m_bound_tlas.update(frame_index, bound)) {
		return;
	}

	DescriptorWriter writer;
	writer.accelerationStructure(*m_sets[frame_index], *m_scene_binding, tlas);
	writer.flush(m_core->getDevice());
}

}

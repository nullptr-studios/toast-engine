/// @file VulkanPipeline.cpp
/// @author dario
/// @date 16/05/2026

#include "toast/renderer/shaders/vulkan_pipeline.hpp"

#include "toast/renderer/shaders/spirv_entry_points.hpp"

#include <algorithm>
#include <atomic>
#include <format>
#include <mutex>
#include <optional>

namespace renderer {

namespace {
auto statisticsFlags(const VulkanCore& core) -> vk::PipelineCreateFlags {
	return core.isPipelineStatsEnabled() ? vk::PipelineCreateFlagBits::eCaptureStatisticsKHR : vk::PipelineCreateFlags {};
}

/// One line per stage the driver compiled, with whatever it reports such as register count, see
/// VulkanCore::isPipelineStatsEnabled
void logPipelineStatistics(const VulkanCore& core, vk::Pipeline pipeline, const std::string& name) {
	if (!core.isPipelineStatsEnabled()) {
		return;
	}
	const auto& device = core.getDevice();
	const auto executables = device.getPipelineExecutablePropertiesKHR(vk::PipelineInfoKHR(pipeline));
	for (uint32_t index = 0; index < executables.size(); ++index) {
		std::string line;
		for (const auto& statistic : device.getPipelineExecutableStatisticsKHR(vk::PipelineExecutableInfoKHR(pipeline, index))) {
			switch (statistic.format) {
				case vk::PipelineExecutableStatisticFormatKHR::eBool32:
					line += std::format("{}={} ", statistic.name.data(), statistic.value.b32 != VK_FALSE);
					break;
				case vk::PipelineExecutableStatisticFormatKHR::eInt64:
					line += std::format("{}={} ", statistic.name.data(), statistic.value.i64);
					break;
				case vk::PipelineExecutableStatisticFormatKHR::eUint64:
					line += std::format("{}={} ", statistic.name.data(), statistic.value.u64);
					break;
				case vk::PipelineExecutableStatisticFormatKHR::eFloat64:
					line += std::format("{}={:.2f} ", statistic.name.data(), statistic.value.f64);
					break;
			}
		}
		TOAST_INFO("Render", "Pipeline stats {} [{}]: {}", name, executables[index].name.data(), line);
	}
}

auto createShaderModule(const vk::raii::Device& device, std::span<const std::byte> spirv) -> vk::raii::ShaderModule {
	if (spirv.empty()) {
		TOAST_CRITICAL("Render", "Shader SPIR-V bytecode is empty!");
	}

	const auto byte_count = spirv.size_bytes();
	if ((byte_count % sizeof(uint32_t)) != 0) {
		TOAST_CRITICAL("Render", "Shader SPIR-V bytecode size is not 32-bit aligned!");
	}

	const auto* words = reinterpret_cast<const uint32_t*>(spirv.data());
	const vk::ShaderModuleCreateInfo shader_module_ci({}, byte_count, words);
	return {device, shader_module_ci};
}

/// Swaps a split-entry-points bundle for the module of the entry each stage uses, so the rest only sees plain SPIR-V
static auto unbundled(const VulkanPipeline::Config& config) -> VulkanPipeline::Config {
	const auto pick = [&](const std::vector<std::byte>& bytes, const std::string& entry) -> std::vector<std::byte> {
		const auto code = spirv::bundleEntry(bytes, entry);
		if (code.empty()) {
			TOAST_CRITICAL("Render", "{}: entry point '{}' is not in the shader's split entry point bundle", config.debug_name, entry);
		}
		return {code.begin(), code.end()};
	};

	VulkanPipeline::Config out = config;
	if (config.pipeline_type != VulkanPipeline::PipelineType::graphics) {
		out.shader_spirv = pick(config.shader_spirv, config.compute_entry);
		return out;
	}
	const bool mesh = !config.mesh_entry.empty();
	const bool shared_bundle = spirv::isBundle(config.shader_spirv);
	if ((!config.depth_only || config.depth_fragment) &&
	    (spirv::isBundle(config.fragment_spirv) || (config.fragment_spirv.empty() && shared_bundle))) {
		out.fragment_spirv = pick(config.fragment_spirv.empty() ? config.shader_spirv : config.fragment_spirv, config.fragment_entry);
	}
	if (mesh && !config.task_entry.empty() &&
	    (spirv::isBundle(config.task_spirv) || (config.task_spirv.empty() && shared_bundle))) {
		out.task_spirv = pick(config.task_spirv.empty() ? config.shader_spirv : config.task_spirv, config.task_entry);
	}
	if (shared_bundle) {
		out.shader_spirv = pick(config.shader_spirv, mesh ? config.mesh_entry : config.vertex_entry);
	}
	return out;
}

auto createGraphicsPipelineImpl(
    const VulkanCore& core, const VulkanPipeline::Config& config, const vk::raii::ShaderModule& shader_module,
    const vk::raii::ShaderModule* task_module, const vk::raii::ShaderModule* fragment_module,
    const vk::PipelineLayout& pipeline_layout
) -> vk::raii::Pipeline {
	ZoneScoped;
	const auto& device = core.getDevice();

	// The create infos point into these strings
	const bool mesh = !config.mesh_entry.empty();
	const std::string vertex_entry =
	    mesh ? std::string {}
			     : spirv::resolveEntryPoint(config.shader_spirv, spirv::ExecutionModel::vertex, config.vertex_entry, config.debug_name);
	const std::span<const std::byte> task_spirv = config.task_spirv.empty() ? config.shader_spirv : config.task_spirv;
	const std::string task_entry =
	    mesh && !config.task_entry.empty()
	        ? spirv::resolveEntryPoint(task_spirv, spirv::ExecutionModel::task, config.task_entry, config.debug_name)
	        : std::string {};
	const std::string mesh_entry =
	    mesh ? spirv::resolveEntryPoint(config.shader_spirv, spirv::ExecutionModel::mesh, config.mesh_entry, config.debug_name)
			     : std::string {};
	const bool has_fragment_stage = !config.depth_only || config.depth_fragment;
	const std::span<const std::byte> fragment_spirv = config.fragment_spirv.empty() ? config.shader_spirv : config.fragment_spirv;
	const std::string fragment_entry =
	    has_fragment_stage
	        ? spirv::resolveEntryPoint(fragment_spirv, spirv::ExecutionModel::fragment, config.fragment_entry, config.debug_name)
	        : config.fragment_entry;

	std::vector<vk::SpecializationMapEntry> specialization_entries;
	specialization_entries.reserve(config.specialization_constants.size());
	for (uint32_t i = 0; i < config.specialization_constants.size(); ++i) {
		specialization_entries.emplace_back(i, static_cast<uint32_t>(i * sizeof(uint32_t)), sizeof(uint32_t));
	}
	const vk::SpecializationInfo specialization_info(
	    static_cast<uint32_t>(specialization_entries.size()),
	    specialization_entries.data(),
	    config.specialization_constants.size() * sizeof(uint32_t),
	    config.specialization_constants.data()
	);
	const vk::SpecializationInfo* specialization = specialization_entries.empty() ? nullptr : &specialization_info;

	std::vector<vk::PipelineShaderStageCreateInfo> shader_stages;
	if (mesh) {
		if (!task_entry.empty()) {
			shader_stages.emplace_back(
			    vk::PipelineShaderStageCreateFlags {},
			    vk::ShaderStageFlagBits::eTaskEXT,
			    task_module != nullptr ? **task_module : *shader_module,
			    task_entry.c_str(),
			    specialization
			);
		}
		shader_stages.emplace_back(
		    vk::PipelineShaderStageCreateFlags {},
		    vk::ShaderStageFlagBits::eMeshEXT,
		    *shader_module,
		    mesh_entry.c_str(),
		    specialization
		);
	} else {
		shader_stages.emplace_back(
		    vk::PipelineShaderStageCreateFlags {},
		    vk::ShaderStageFlagBits::eVertex,
		    *shader_module,
		    vertex_entry.c_str(),
		    specialization
		);
	}
	if (has_fragment_stage) {
		shader_stages.emplace_back(
		    vk::PipelineShaderStageCreateFlags {},
		    vk::ShaderStageFlagBits::eFragment,
		    fragment_module != nullptr ? **fragment_module : *shader_module,
		    fragment_entry.c_str(),
		    specialization
		);
	}

	std::vector<vk::Format> color_attachment_formats {config.color_format};
	color_attachment_formats.insert(
	    color_attachment_formats.end(), config.extra_color_formats.begin(), config.extra_color_formats.end()
	);
	vk::PipelineRenderingCreateInfo rendering_ci {};
	rendering_ci.colorAttachmentCount = config.depth_only ? 0u : static_cast<uint32_t>(color_attachment_formats.size());
	rendering_ci.pColorAttachmentFormats = config.depth_only ? nullptr : color_attachment_formats.data();
	if (config.depth_format.has_value()) {
		rendering_ci.depthAttachmentFormat = *config.depth_format;
	}
	if (config.stencil_format.has_value()) {
		rendering_ci.stencilAttachmentFormat = *config.stencil_format;
	}
	rendering_ci.viewMask = config.view_mask;

	const uint32_t vertex_binding_count =
	    config.vertex_attributes.empty() ? 0 : static_cast<uint32_t>(config.vertex_bindings.size());
	const vk::PipelineVertexInputStateCreateInfo vertex_input_ci(
	    {},
	    vertex_binding_count,
	    config.vertex_bindings.data(),
	    static_cast<uint32_t>(config.vertex_attributes.size()),
	    config.vertex_attributes.data()
	);
	const vk::PipelineInputAssemblyStateCreateInfo input_assembly_ci({}, config.topology);

	const vk::PipelineViewportStateCreateInfo viewport_state_ci({}, 1, nullptr, 1, nullptr);

	std::vector<vk::DynamicState> dynamic_states {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
	if (config.stencil_replace) {
		dynamic_states.push_back(vk::DynamicState::eStencilWriteMask);
		dynamic_states.push_back(vk::DynamicState::eStencilReference);
	}
	const vk::PipelineDynamicStateCreateInfo dynamic_state_ci(
	    {}, static_cast<uint32_t>(dynamic_states.size()), dynamic_states.data()
	);

	const bool depth_bias_enable = config.depth_bias_constant != 0.0f || config.depth_bias_slope != 0.0f;
	const vk::PipelineRasterizationStateCreateInfo rasterization_state_ci(
	    {},
	    config.depth_clamp,
	    false,
	    vk::PolygonMode::eFill,
	    config.cull_mode,
	    config.front_face,
	    depth_bias_enable,
	    config.depth_bias_constant,
	    0.0f,
	    config.depth_bias_slope,
	    1.0f
	);

	const vk::PipelineMultisampleStateCreateInfo multisample_state_ci({}, vk::SampleCountFlagBits::e1);

	using BlendPreset = VulkanPipeline::BlendPreset;
	auto blend_preset = config.blend_preset;
	if (blend_preset == BlendPreset::none && config.blend_enable) {
		blend_preset = BlendPreset::alpha;
	}

	vk::BlendFactor src_factor = vk::BlendFactor::eOne;
	vk::BlendFactor dst_factor = vk::BlendFactor::eZero;
	switch (blend_preset) {
		case BlendPreset::alpha:
			src_factor = vk::BlendFactor::eSrcAlpha;
			dst_factor = vk::BlendFactor::eOneMinusSrcAlpha;
			break;
		case BlendPreset::premultiplied:
			src_factor = vk::BlendFactor::eOne;
			dst_factor = vk::BlendFactor::eOneMinusSrcAlpha;
			break;
		case BlendPreset::additive:
			src_factor = vk::BlendFactor::eOne;
			dst_factor = vk::BlendFactor::eOne;
			break;
		case BlendPreset::multiply:
			src_factor = vk::BlendFactor::eDstColor;
			dst_factor = vk::BlendFactor::eZero;
			break;
		case BlendPreset::dual_source:
			src_factor = vk::BlendFactor::eOne;
			dst_factor = vk::BlendFactor::eSrc1Color;
			break;
		case BlendPreset::none: break;
	}

	const vk::ColorComponentFlags rgb_write =
	    vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG | vk::ColorComponentFlagBits::eB;

	std::vector<vk::PipelineColorBlendAttachmentState> color_blend_attachments;
	if (config.write_color_alpha) {
		color_blend_attachments.emplace_back(
		    blend_preset != BlendPreset::none,
		    src_factor,
		    dst_factor,
		    vk::BlendOp::eAdd,
		    vk::BlendFactor::eOne,
		    vk::BlendFactor::eZero,
		    vk::BlendOp::eAdd,
		    !config.write_color ? vk::ColorComponentFlags {} : rgb_write | vk::ColorComponentFlagBits::eA
		);
	} else {
		color_blend_attachments.emplace_back(
		    blend_preset != BlendPreset::none,
		    src_factor,
		    dst_factor,
		    vk::BlendOp::eAdd,
		    vk::BlendFactor::eOne,
		    vk::BlendFactor::eZero,
		    vk::BlendOp::eAdd,
		    !config.write_color ? vk::ColorComponentFlags {} : rgb_write
		);
	}

	for (size_t extra = 0; extra < config.extra_color_formats.size(); ++extra) {
		const bool blended = blend_preset != BlendPreset::none && ((config.extra_blend_mask >> extra) & 1u) != 0;
		color_blend_attachments.emplace_back(
		    blended,
		    blended ? src_factor : vk::BlendFactor::eOne,
		    blended ? dst_factor : vk::BlendFactor::eZero,
		    vk::BlendOp::eAdd,
		    vk::BlendFactor::eOne,
		    vk::BlendFactor::eZero,
		    vk::BlendOp::eAdd,
		    config.write_extra_color ? (rgb_write | vk::ColorComponentFlagBits::eA) : vk::ColorComponentFlags {}
		);
	}

	const vk::PipelineColorBlendStateCreateInfo color_blend_state_ci(
	    {},
	    false,
	    vk::LogicOp::eCopy,
	    config.depth_only ? 0u : static_cast<uint32_t>(color_blend_attachments.size()),
	    config.depth_only ? nullptr : color_blend_attachments.data(),
	    std::array {0.0f, 0.0f, 0.0f, 0.0f}
	);

	const bool has_depth_stencil = config.depth_format.has_value() || config.stencil_format.has_value();
	const vk::StencilOpState stencil_op(
	    vk::StencilOp::eKeep, vk::StencilOp::eReplace, vk::StencilOp::eKeep, vk::CompareOp::eAlways, 0xFFu, 0u, 0u
	);
	vk::PipelineDepthStencilStateCreateInfo depth_stencil_state_ci {};
	if (has_depth_stencil) {
		depth_stencil_state_ci = vk::PipelineDepthStencilStateCreateInfo(
		    {},
		    config.depth_format.has_value() && config.depth_test,
		    config.depth_format.has_value() && config.depth_write,
		    config.depth_compare,                                          // depthCompareOp
		    false,                                                         // depthBoundsTestEnable
		    config.stencil_replace,                                        // stencilTestEnable
		    config.stencil_replace ? stencil_op : vk::StencilOpState(),    // front
		    config.stencil_replace ? stencil_op : vk::StencilOpState(),    // back
		    0.0f,                                                          // minDepthBounds
		    1.0f                                                           // maxDepthBounds
		);
	}

	// Keep combiners so only this pipeline rate applies
	vk::PipelineFragmentShadingRateStateCreateInfoKHR shading_rate_ci {};
	shading_rate_ci.fragmentSize = config.fragment_shading_rate;
	shading_rate_ci.combinerOps =
	    std::array {vk::FragmentShadingRateCombinerOpKHR::eKeep, vk::FragmentShadingRateCombinerOpKHR::eKeep};
	if (core.isFragmentShadingRateSupported() &&
	    (config.fragment_shading_rate.width > 1 || config.fragment_shading_rate.height > 1)) {
		rendering_ci.pNext = &shading_rate_ci;
	}

	vk::GraphicsPipelineCreateInfo pipeline_ci {};
	pipeline_ci.flags = statisticsFlags(core);
	pipeline_ci.pNext = &rendering_ci;
	pipeline_ci.stageCount = static_cast<uint32_t>(shader_stages.size());
	pipeline_ci.pStages = shader_stages.data();
	// Mesh pipelines must leave both null
	pipeline_ci.pVertexInputState = mesh ? nullptr : &vertex_input_ci;
	pipeline_ci.pInputAssemblyState = mesh ? nullptr : &input_assembly_ci;
	pipeline_ci.pViewportState = &viewport_state_ci;
	pipeline_ci.pRasterizationState = &rasterization_state_ci;
	pipeline_ci.pMultisampleState = &multisample_state_ci;
	pipeline_ci.pColorBlendState = &color_blend_state_ci;
	pipeline_ci.pDynamicState = &dynamic_state_ci;
	if (has_depth_stencil) {
		pipeline_ci.pDepthStencilState = &depth_stencil_state_ci;
	}
	pipeline_ci.layout = pipeline_layout;
	pipeline_ci.renderPass = nullptr;

	auto pipelines = device.createGraphicsPipelines(core.getPipelineCache(), pipeline_ci);
	return std::move(pipelines[0]);
}

auto createComputePipelineImpl(
    const VulkanCore& core, const VulkanPipeline::Config& config, const vk::raii::ShaderModule& shader_module,
    const vk::PipelineLayout& pipeline_layout
) -> vk::raii::Pipeline {
	ZoneScoped;
	const auto& device = core.getDevice();
	const std::string compute_entry =
	    spirv::resolveEntryPoint(config.shader_spirv, spirv::ExecutionModel::compute, config.compute_entry, config.debug_name);
	const vk::PipelineShaderStageCreateInfo shader_stage_ci(
	    {}, vk::ShaderStageFlagBits::eCompute, *shader_module, compute_entry.c_str()
	);

	const vk::ComputePipelineCreateInfo pipeline_ci(statisticsFlags(core), shader_stage_ci, pipeline_layout);
	auto pipelines = device.createComputePipelines(core.getPipelineCache(), pipeline_ci);
	return std::move(pipelines[0]);
}
}

VulkanPipeline::VulkanPipeline(const VulkanCore& core, const Config& config) {
	rebuild(core, config);
}

namespace {

std::mutex g_build_mutex;
std::vector<std::string> g_building;
std::atomic<uint64_t> g_built {0};

/// Lists the pipeline as building for the startup splash while the driver compiles it
class BuildActivityScope {
public:
	explicit BuildActivityScope(std::string name) : m_name(std::move(name)) {
		const std::lock_guard lock(g_build_mutex);
		g_building.push_back(m_name);
	}

	~BuildActivityScope() {
		{
			const std::lock_guard lock(g_build_mutex);
			if (const auto it = std::ranges::find(g_building, m_name); it != g_building.end()) {
				g_building.erase(it);
			}
		}
		g_built.fetch_add(1, std::memory_order_release);
	}

	BuildActivityScope(const BuildActivityScope&) = delete;
	auto operator=(const BuildActivityScope&) -> BuildActivityScope& = delete;

private:
	std::string m_name;
};

}

auto pipelineBuildActivity() -> PipelineBuildActivity {
	const std::lock_guard lock(g_build_mutex);
	return {.built = g_built.load(std::memory_order_acquire), .building = g_building};
}

auto pipelinesBuilt() noexcept -> uint64_t {
	return g_built.load(std::memory_order_acquire);
}

auto VulkanPipeline::rebuild(const VulkanCore& core, const Config& bundled_config) -> void {
	ZoneScoped;
	reset();
	const bool bundled = spirv::isBundle(bundled_config.shader_spirv) || spirv::isBundle(bundled_config.fragment_spirv) ||
	                     spirv::isBundle(bundled_config.task_spirv);
	std::optional<Config> unbundled_config;
	const Config& config = bundled ? unbundled_config.emplace(unbundled(bundled_config)) : bundled_config;

	if (!config.pipeline_layout) {
		TOAST_CRITICAL("Render", "A valid pipeline_layout must be provided!");
	}

	if (config.depth_format.has_value() && *config.depth_format == vk::Format::eUndefined) {
		TOAST_CRITICAL("Render", "Pipeline depth format cannot be undefined!");
	}
	if (config.pipeline_type == PipelineType::graphics) {
		if (config.color_format == vk::Format::eUndefined && !config.depth_only) {
			TOAST_CRITICAL("Render", "Graphics pipeline requires a valid color format!");
		}
		if (config.depth_only && !config.depth_format.has_value() && !config.stencil_format.has_value()) {
			TOAST_CRITICAL("Render", "Depth-only graphics pipeline requires a depth format!");
		}
		if (config.extent.width == 0 || config.extent.height == 0) {
			TOAST_CRITICAL("Render", "Graphics pipeline requires a non-zero extent!");
		}
	}

	const BuildActivityScope activity(config.debug_name.empty() ? std::string("Pipeline") : config.debug_name);
	const auto& device = core.getDevice();
	m_shader_module.emplace(createShaderModule(device, config.shader_spirv));
	if (!config.task_spirv.empty()) {
		m_task_module.emplace(createShaderModule(device, config.task_spirv));
	}
	if (!config.fragment_spirv.empty()) {
		m_fragment_module.emplace(createShaderModule(device, config.fragment_spirv));
	}

	if (config.pipeline_type == PipelineType::graphics) {
		m_pipeline = createGraphicsPipelineImpl(
		    core,
		    config,
		    *m_shader_module,
		    m_task_module.has_value() ? &*m_task_module : nullptr,
		    m_fragment_module.has_value() ? &*m_fragment_module : nullptr,
		    config.pipeline_layout
		);
	} else {
		m_pipeline = createComputePipelineImpl(core, config, *m_shader_module, config.pipeline_layout);
	}

	if (!config.debug_name.empty()) {
		setDebugName(core, **m_shader_module, config.debug_name + " ShaderModule");
		setDebugName(core, *m_pipeline, config.debug_name + " Pipeline");
	}
	logPipelineStatistics(core, *m_pipeline, config.debug_name);
}

auto VulkanPipeline::reset() -> void {
	m_shader_module.reset();
	m_task_module.reset();
	m_fragment_module.reset();
	m_pipeline = nullptr;
}
}

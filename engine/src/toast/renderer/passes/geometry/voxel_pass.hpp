/**
 * @file voxel_pass.hpp
 * @author dario
 * @date 13/09/2026
 */

#pragma once

#include "toast/renderer/core/descriptor_cache.hpp"
#include "toast/renderer/core/prepare_job.hpp"
#include "toast/renderer/passes/render_pass_base.hpp"
#include "toast/renderer/resources/hiz_pyramid.hpp"
#include "toast/renderer/resources/post_process_target.hpp"
#include "toast/renderer/resources/scene_descriptor_set.hpp"
#include "toast/renderer/shaders/shader_layout.hpp"
#include "toast/renderer/shaders/vulkan_pipeline.hpp"
#include "toast/renderer/voxel/voxel_gpu_storage.hpp"

#include <array>
#include <chrono>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace renderer {
class VulkanCore;
class VoxelGpuStorage;
struct VoxelInstanceGpu;

/// Deferred so lighting runs once per visible voxel pixel not once per march
class VoxelPass : public IRenderPass {
public:
	VoxelPass(const VulkanCore& core, vk::Format scene_format, vk::Format depth_format, vk::Extent2D extent);

	[[nodiscard]]
	auto stage() const -> RenderStage override {
		return RenderStage::voxel_gbuffer;
	}

	/// Starts prepareInstances() on a worker so it overlaps recording up to prepare()
	void update(uint32_t frame_index, float dt) override;
	void finishPrepare() override;

	/// @returns false when nothing draws so the caller skips both voxel scopes
	[[nodiscard]]
	auto prepare(uint32_t frame_index) -> bool;

	/// Outside any rendering scope after prepare() and before record()
	void recordCellCull(vk::CommandBuffer cmd, uint32_t frame_index, vk::Extent2D scene_extent);

	/// Inside the voxel G-buffer scope after prepare() for everything the previous pyramid did not hide
	void record(vk::CommandBuffer cmd, uint32_t frame_index, uint32_t image_index) override;

	/// The renderer then runs recordOcclusion() and a second G-buffer scope for recordLate()
	[[nodiscard]]
	auto occlusionActive() const -> bool {
		return m_occlusion_active;
	}

	/// Outside any rendering scope with depth in depth_sampled
	void recordOcclusion(vk::CommandBuffer cmd, uint32_t frame_index, vk::Extent2D scene_extent);

	/// Inside a G-buffer scope that loads the early draws
	void recordLate(vk::CommandBuffer cmd, uint32_t frame_index);

	/// A depth only scope for recordQuadDepth() precedes each G-buffer scope except on the mesh shader path
	[[nodiscard]]
	auto nearQuadDepthPass() const -> bool {
		return m_near_voxels > 0.0f && !m_mesh_shading;
	}

	/// Inside a depth only scope before the G-buffer scope that shades the same quads
	void recordQuadDepth(vk::CommandBuffer cmd, uint32_t frame_index, bool late);

	/// Writes scene colour indirect rounded normal and noisy diffuse while reading the G-buffer and depth
	void recordLighting(vk::CommandBuffer cmd, uint32_t frame_index, vk::Extent2D viewport);

	[[nodiscard]]
	auto giGatherActive() const noexcept -> bool {
		return m_gi_gather;
	}

	/// The denoised gather shades a checkerboard packed into the left half of the GI target, see voxel_lighting giGatherHalf
	[[nodiscard]]
	auto giGatherPacked() const noexcept -> bool {
		return m_gi_gather && m_denoise_active;
	}

	/// Inside a scope over the half resolution GI target and before recordLighting() which upsamples it
	void recordGiGather(vk::CommandBuffer cmd, uint32_t frame_index, vk::Extent2D viewport);

	/// After prepare() whether recordAmbient() has rays to trace
	[[nodiscard]]
	auto ambientRaysActive() const noexcept -> bool {
		return m_ambient_rays;
	}

	/// Inside a half resolution scope over the ambient occlusion target before recordAmbient() upsamples it
	void recordAmbientTrace(vk::CommandBuffer cmd, uint32_t frame_index);

	/// Inside a scope over noisy diffuse alone with the scene normal sampleable and before recordMarched()
	void recordAmbient(vk::CommandBuffer cmd, uint32_t frame_index);

	/// Inside a scope over scene colour noisy terms and reservoirs with the scene normal sampleable
	void recordMarched(vk::CommandBuffer cmd, uint32_t frame_index);

	struct GlassDraw {
		float distance_squared = 0.0f;
		uint32_t instance = 0;
		uint32_t brick = 0;
		/// The camera is within the near plane of the brick so it draws back faces with exact depth
		bool inside = false;
	};

	/// NDC rect around every glass brick drawn this frame, empty when one crosses the near plane and could cover anything
	[[nodiscard]]
	auto glassScreenBounds() const -> std::optional<glm::vec4> {
		return m_glass_screen_bounds;
	}

	/// Far to near in the order recordGlass() indexes them and empty when no glass draws this frame
	[[nodiscard]]
	auto glassDraws() const -> std::span<const GlassDraw> {
		return m_glass_count > 0 ? std::span<const GlassDraw>(m_glass_draws) : std::span<const GlassDraw> {};
	}

	/// Inside the world scope after the sky
	void recordGlass(vk::CommandBuffer cmd, uint32_t frame_index, uint32_t first, uint32_t count);

	/// After every blended draw
	void recordGlassSurfaces(vk::CommandBuffer cmd, uint32_t frame_index);

	/// Nearest glass surface into its own depth and the glass mask, before any blended draw
	void recordGlassNearest(vk::CommandBuffer cmd, uint32_t frame_index);

	void setBackdropDepthValid(bool valid) noexcept { m_backdrop_depth_valid = valid; }

	/// Whether the nearest glass depth was written this frame so blended glass lights only its front layer fully
	void setNearestGlassValid(bool valid) noexcept { m_nearest_glass_valid = valid; }

	/// After prepare() whether the lighting scope writes denoised terms
	[[nodiscard]]
	auto denoiseActive() const -> bool {
		return m_denoise_active;
	}

	/// After prepare() whether recordSpatial() follows the lighting scope
	[[nodiscard]]
	auto spatialActive() const -> bool {
		return m_spatial_active;
	}

	/// Inside a scope over the noisy terms and this frame's reservoirs with the candidates and scene normal sampleable
	void recordSpatial(vk::CommandBuffer cmd, uint32_t frame_index, vk::Extent2D viewport);

	/// Outside any scope with the noisy terms motion albedo face normal and depth sampleable
	void recordDenoiseTemporal(vk::CommandBuffer cmd, uint32_t frame_index);

	/// Inside a scope over the scene colour alone
	void recordDenoiseComposite(vk::CommandBuffer cmd, uint32_t frame_index);

	/// After prepare() whether marched terms reach colour without the denoiser
	[[nodiscard]]
	auto marchedCompositeActive() const noexcept -> bool {
		return !m_denoise_active && (m_marched_lights || m_ambient_rays);
	}

	/// Inside a scope over the scene colour alone with the noisy terms sampleable
	void recordMarchedComposite(vk::CommandBuffer cmd, uint32_t frame_index);

	/// After the G-buffer and depth targets are recreated since a new view can reuse a destroyed handle value
	void onTargetsRecreated();

	[[nodiscard]]
	auto name() const -> std::string_view override {
		return "Voxels";
	}

	static constexpr uint32_t k_max_instances = 4096;

	static constexpr uint32_t k_max_glass_bricks = 65536;

private:
	/// Throttles the over limit warning
	std::chrono::steady_clock::time_point m_last_limit_warning;

	/// Mirrors voxel.slang PushConstants
	struct PushConstants {
		uint32_t instance_index = 0;
		uint32_t bucket = 0;
		uint32_t mode = 0;
		uint32_t quad_capacity = 0;
		/// Pyramid levels the mesh task stage tests late near bricks against and 0 skips it
		uint32_t hiz_levels = 0;
		uint32_t hiz_width = 0;
		uint32_t hiz_height = 0;
		uint32_t pad = 0;
	};

	/// Mirrors voxel.slang kDrawVolume and kDrawCells
	static constexpr uint32_t k_draw_volume = 0;
	static constexpr uint32_t k_draw_cells = 1;

	/// Mirrors voxel_cells.slang CellCullPush
	struct CellCullPush {
		glm::mat4 view_projection {1.0f};
		glm::vec4 camera_near {0.0f};
		uint32_t total_cells = 0;
		uint32_t instance_count = 0;
		uint32_t phase = 0;
		uint32_t quad_capacity = 0;
		float near_voxels = 0.0f;
		uint32_t hiz_levels = 0;
		uint32_t hiz_width = 0;
		uint32_t hiz_height = 0;
	};

	/// Mirrors voxel_cells.slang HizView
	struct HizView {
		glm::mat4 view_projection {1.0f};
	};

	/// Mirrors voxel_dda.slang kCellBucketCount and the word layout after it
	static constexpr uint32_t k_cell_bucket_count = 17;
	static constexpr uint32_t k_late_list = k_cell_bucket_count;
	static constexpr uint32_t k_cell_draw_count = k_cell_bucket_count + 1;
	static constexpr uint32_t k_near_list = k_cell_draw_count;
	static constexpr uint32_t k_near_band_count = 4;
	static constexpr uint32_t k_retest_list = k_near_list + k_near_band_count;
	static constexpr uint32_t k_late_near_list = k_retest_list + 1;
	static constexpr uint32_t k_cell_list_count = k_late_near_list + 1;
	static constexpr uint32_t k_cell_offsets_word = k_cell_draw_count * 4;
	static constexpr uint32_t k_cell_cursors_word = k_cell_offsets_word + k_cell_list_count;
	static constexpr uint32_t k_near_dispatch_word = k_cell_cursors_word + k_cell_list_count;
	static constexpr uint32_t k_retest_dispatch_word = k_near_dispatch_word + 3;
	static constexpr uint32_t k_late_mesh_dispatch_word = k_retest_dispatch_word + 3;
	static constexpr uint32_t k_quad_draw_word = k_late_mesh_dispatch_word + 3;
	static constexpr uint32_t k_late_quad_draw_word = k_quad_draw_word + 4;
	static constexpr uint32_t k_near_task_word = k_late_quad_draw_word + 4;
	static constexpr uint32_t k_late_task_word = k_near_task_word + 3;
	static constexpr uint32_t k_occlusion_stats_word = k_late_task_word + 3;
	static constexpr uint32_t k_cell_args_words = k_occlusion_stats_word + 2;
	static constexpr uint32_t k_min_quad_capacity = 65536;
	/// Ten bits per axis in voxel_dda.slang packCell
	static constexpr uint32_t k_max_coarse_dim = 1024;
	static constexpr uint32_t k_min_cell_capacity = 4096;

	/// Per frame in flight
	struct CellBuffers {
		/// Instance index and packed cell per surviving cell
		std::optional<vma::raii::Buffer> cells;
		/// Count phase result per cell of the dispatch
		std::optional<vma::raii::Buffer> classes;
		/// Indirect commands then list offsets and cursors then the mesh dispatch and the quad draw
		std::optional<vma::raii::Buffer> args;
		uint32_t capacity = 0;
		/// Cell entry index and packed quad per meshed face run
		std::optional<vma::raii::Buffer> quads;
		uint32_t quad_capacity = 0;
		/// Quad draw vertex count for growing the quad buffer then the occlusion stats words
		std::optional<vma::raii::Buffer> readback;
		/// The early test ran when this slot last recorded so its stats describe occlusion
		bool measured = false;
		/// HizView for the early test
		std::optional<vma::raii::Buffer> hiz_view;
	};

	/// Mirrors voxel_lighting.slang LightingPushConstants
	struct LightingPushConstants {
		glm::mat4 inverse_view_projection {1.0f};
		glm::vec4 viewport {0.0f};
		/// x instances with bounds y light sampling candidates z marched light routing w sun reach in meters
		glm::uvec4 lighting {0u};
		/// x 1 with last frame's reservoirs y M cap z reservoirs reused
		glm::uvec4 reuse {0u};
	};

	void createCells(const VulkanCore& core);
	void ensureCellCapacity(uint32_t frame_index, uint32_t cells);
	void ensureQuadCapacity(uint32_t frame_index, uint32_t quads);
	/// The cull and mesh dispatches wrote these before the draws read them
	void afterCullWrites(vk::CommandBuffer cmd, uint32_t frame_index, sync::BarrierBatch& barriers);
	/// Vertex pulled quads from the compute mesher or task and mesh shaders from the near list itself
	void recordNearQuads(vk::CommandBuffer cmd, uint32_t frame_index, bool late, bool depth_only);
	/// After the last cull or mesh dispatch of the frame so the readback holds every quad
	void recordReadback(vk::CommandBuffer cmd, uint32_t frame_index, sync::BarrierBatch& barriers);
	/// Idles occlusion culling while the early test hides too little to pay for the late passes
	void updateOcclusionMode(uint32_t retest_cells, uint32_t listed_cells);
	void writeCellDescriptors(uint32_t frame_index);
	/// After the pyramid is created since its view changes with the depth target
	void writeHizDescriptors();
	void recordCellDraws(vk::CommandBuffer cmd, uint32_t frame_index);
	/// The lighting sets and last recordLighting() push constants for a pipeline on the lighting layout
	void bindMarched(vk::CommandBuffer cmd, uint32_t frame_index, const VulkanPipeline& pipeline);

	enum class Cull : uint8_t {
		back,
		front,
	};

	enum class Depth : uint8_t {
		/// SV_DepthGreaterEqual with the camera outside
		conservative,
		/// SV_Depth with the camera inside
		exact,
	};

	struct Draw {
		uint32_t instance = 0;
		Cull cull = Cull::back;
		Depth depth = Depth::conservative;
	};

	void createInstanceBuffers(const VulkanCore& core);
	void createDescriptors(const VulkanCore& core, const ShaderReflection& reflection);
	void createLighting(const VulkanCore& core, vk::Format scene_format, vk::Extent2D extent);
	void createGlass(const VulkanCore& core, vk::Format scene_format, vk::Format depth_format, vk::Extent2D extent);
	enum class GlassStage : uint8_t {
		blend,
		surface,
		nearest
	};
	/// Front faced outside bricks then back faced inside bricks of the run
	void recordGlassBricks(vk::CommandBuffer cmd, uint32_t frame_index, GlassStage stage, uint32_t first, uint32_t count);
	/// Sorts the glass bricks of the instances written this frame far to near into the glass buffer
	void prepareGlass(
	    uint32_t frame_index, const VoxelGpuStorage& storage, std::span<const VoxelInstanceGpu> instances, bool glass_ready
	);
	/// Draw list, instance and bounds buffers, fresh regions, ambient grid and glass list from the frame snapshot only,
	/// so it runs on a worker; @returns false when nothing draws
	auto prepareInstances(uint32_t frame_index, bool glass_ready) -> bool;
	void clearInstances();
	[[nodiscard]]
	auto glassReady() const -> bool;

	void bindStorage(uint32_t frame_index, const std::shared_ptr<const VoxelGpuStorage>& storage);

	const VulkanCore* m_core = nullptr;
	ShaderLayout m_shader_layout;

	/// Indexed [cull][depth]
	std::array<std::array<VulkanPipeline, 2>, 2> m_pipelines;

	SceneDescriptorSets m_scene_sets;

	std::vector<vk::raii::DescriptorSet> m_storage_sets;

	std::vector<vma::raii::Buffer> m_instance_buffers;
	/// voxel_dda.slang VoxelBuffers of every set of this pass
	VoxelBufferTable m_voxel_buffers;

	DescriptorCache<std::shared_ptr<const VoxelGpuStorage>> m_bound_storage;

	std::vector<Draw> m_draws;

	ShaderLayout m_cell_layout;
	VulkanPipeline m_cell_pipeline;
	VulkanPipeline m_mesh_pipeline;
	VulkanPipeline m_quad_pipeline;
	VulkanPipeline m_quad_depth_pipeline;
	/// voxel_mesh.slang only on devices with mesh shaders
	VulkanPipeline m_mesh_quad_pipeline;
	PFN_vkCmdDrawMeshTasksIndirectEXT m_draw_mesh_tasks_indirect = nullptr;
	/// Near cells mesh in task and mesh shaders this frame instead of the compute mesher
	bool m_mesh_shading = false;
	std::vector<vk::raii::DescriptorSet> m_cell_sets;
	std::vector<CellBuffers> m_cell_buffers;

	bool m_cells_active = false;
	bool m_occlusion_active = false;

	enum class OcclusionMode : uint8_t {
		engaged,
		/// No pyramid and no late passes until a retry
		idle,
	};
	OcclusionMode m_occlusion_mode = OcclusionMode::engaged;
	/// Consecutive measured frames that hid less than k_occlusion_min_hidden
	uint32_t m_occlusion_low_frames = 0;
	/// Frames left before an idle period engages again to measure
	uint32_t m_occlusion_idle_frames = 0;
	/// The early test only trusts a pyramid built the frame before
	uint64_t m_frame_count = 0;
	uint64_t m_pyramid_frame = 0;
	uint32_t m_total_cells = 0;
	/// What recordCellCull() pushed so the late phase repeats it with only the phase and pyramid changed
	CellCullPush m_cull_push;
	HiZPyramid m_hiz;
	/// Cells closer than this many voxels are meshed this frame and 0 marches all of them
	float m_near_voxels = 0.0f;

	ShaderLayout m_lighting_layout;
	VulkanPipeline m_lighting_pipeline;
	SceneDescriptorSets m_lighting_scene_sets;

	vk::raii::Sampler m_point_sampler = nullptr;
	std::vector<vk::raii::DescriptorSet> m_gbuffer_sets;

	/// voxel_dda.slang storage plus instance bounds so shadow rays march
	std::vector<vk::raii::DescriptorSet> m_lighting_storage_sets;
	/// World bounding sphere per instance in the instance buffer order
	std::vector<vma::raii::Buffer> m_instance_bounds;
	/// Instances an ambient ray can reach per hashed world cell
	std::vector<vma::raii::Buffer> m_ambient_grids;
	std::vector<std::pair<uint32_t, uint32_t>> m_grid_pairs;
	std::vector<uint32_t> m_grid_global;
	/// Counting sort scratch: pairs per bucket then their start, the last instance that entered each bucket, the indices
	std::vector<uint32_t> m_grid_starts;
	std::vector<uint32_t> m_grid_last;
	std::vector<uint32_t> m_grid_indices;
	/// Inputs each slot's grid was last built from, an unchanged frame keeps the buffer as it is
	std::vector<uint64_t> m_grid_signatures;
	/// Prepare scratch copied into the mapped instance and bounds buffers
	std::vector<VoxelInstanceGpu> m_instance_scratch;
	std::vector<glm::vec4> m_bounds_scratch;
	/// Drawn instances then the off screen ones only shadow rays test
	uint32_t m_shadow_instance_count = 0;

	/// Albedo face normal material and depth last written into each set
	DescriptorCache<std::array<vk::ImageView, 13>> m_bound_gbuffer;
	auto updateGbufferSet(uint32_t frame_index) -> bool;
	VulkanPipeline m_gi_gather_pipeline;
	bool m_gi_gather = false;
	bool m_gi_clipmap = false;
	VulkanPipeline m_spatial_pipeline;
	VulkanPipeline m_spatial_opaque_pipeline;
	VulkanPipeline m_marched_pipeline;
	VulkanPipeline m_ambient_pipeline;
	VulkanPipeline m_ambient_trace_pipeline;
	VulkanPipeline m_marched_composite_pipeline;
	bool m_spatial_active = false;
	bool m_scene_glass = false;
	bool m_backdrop_depth_valid = false;
	bool m_nearest_glass_valid = false;
	vk::raii::Sampler m_backdrop_sampler = nullptr;
	vk::raii::Sampler m_backdrop_depth_sampler = nullptr;
	/// Backdrop colour and depth, the nearest glass depth, normal and motion and the glass mask each glass set was written with
	DescriptorCache<std::array<vk::ImageView, 6>> m_bound_backdrop;
	/// The push the lighting draw used so the spatial draw matches it
	LightingPushConstants m_lighting_push;

	/// voxel.slang gFreshRegions per frame in flight
	std::vector<vma::raii::Buffer> m_fresh_regions;
	/// Storage generation whose change regions were last marked reactive
	uint64_t m_region_generation = 0;

	/// Mirrors voxel_denoise.slang DenoisePush
	struct DenoisePush {
		glm::mat4 inverse_view_projection {1.0f};
		glm::mat4 previous_view_projection {1.0f};
		/// x term y 1 with a valid history z spiral rotation w spiral radius in pixels
		glm::vec4 params {0.0f};
		glm::vec4 viewport {0.0f};
	};

	/// rgb filtered term a linear depth it was written at
	static constexpr vk::Format k_denoise_history_format = vk::Format::eR16G16B16A16Sfloat;
	/// voxel_denoise.slang gLuma
	static constexpr vk::Format k_denoise_luma_format = vk::Format::eR16G16Sfloat;
	/// Bindings of voxel_denoise.slang in order
	static constexpr size_t k_denoise_bindings = 12;

	/// Change regions of a newly published storage that voxel.slang marks reactive
	void writeFreshRegions(uint32_t frame_index, const VoxelGpuStorage& storage);
	void writeAmbientGrid(uint32_t frame_index, std::span<const glm::vec4> bounds);
	void createDenoise(const VulkanCore& core, vk::Format scene_format, vk::Extent2D extent);
	void createDenoiseTargets(vk::Extent2D extent);
	void bindDenoise(vk::CommandBuffer cmd, uint32_t frame_index, const VulkanPipeline& pipeline, float term);

	ShaderLayout m_denoise_layout;
	VulkanPipeline m_denoise_temporal_pipeline;
	VulkanPipeline m_denoise_composite_pipeline;
	vk::raii::Sampler m_linear_sampler = nullptr;
	/// Per frame in flight then per history parity
	std::vector<vk::raii::DescriptorSet> m_denoise_sets;
	DescriptorCache<std::array<vk::ImageView, k_denoise_bindings>> m_denoise_bound;
	/// [term][parity] where the temporal pass writes the parity and reads the other
	std::array<std::array<PostProcessTarget, 2>, 2> m_denoise_history;
	/// This frame only, written beside the histories
	PostProcessTarget m_denoise_luma;
	uint32_t m_denoise_parity = 0;
	/// Histories hold the previous frame
	bool m_denoise_valid = false;
	bool m_denoise_frame_valid = false;
	uint64_t m_denoise_sequence = 0;
	/// Some light is marched or sampled this frame
	bool m_marched_lights = false;
	bool m_ambient_rays = false;
	bool m_denoise_active = false;

	/// Mirrors voxel_glass.slang GlassPush
	struct GlassPush {
		uint32_t first = 0;
		uint32_t lit_surfaces = 0;
		uint32_t depth_test = 0;
		float reflection_reach = 0.0f;
		float reflection_roughness = 0.0f;
		uint32_t reflection_steps = 0;
		float reflection_thickness = 0.0f;
		float sun_reach = 0.0f;
		uint32_t inside = 0;
		uint32_t reverse = 0;
		uint32_t count = 0;
		uint32_t nearest_valid = 0;
		uint32_t cost_view = 0;
	};

	/// Blended glass pipelines specialized by voxel_glass.slang kSpecReflection, the index matching kReflection*, then one with
	/// the debug views for render modes other than 0
	enum GlassVariant : uint8_t {
		glass_variant_plain = 0,
		glass_variant_traced = 1,
		glass_variant_screen = 2,
		glass_variant_debug = 3,
		glass_variant_count = 4,
	};

	ShaderLayout m_glass_layout;
	/// Each indexed by GlassDraw::inside and the blended ones by GlassVariant first
	std::array<std::array<VulkanPipeline, 2>, glass_variant_count> m_glass_pipelines;
	std::array<VulkanPipeline, 2> m_glass_surface_pipelines;
	std::array<VulkanPipeline, 2> m_glass_nearest_pipelines;
	/// Fullscreen copy of the pre-pass surface in place of the surface brick walk
	VulkanPipeline m_glass_surface_copy_pipeline;
	/// Outside bricks past VulkanRenderer::voxelGlassCoarseDistance at 2x2, only built with a pipeline shading rate
	std::array<VulkanPipeline, glass_variant_debug> m_glass_far_pipelines;
	SceneDescriptorSets m_glass_scene_sets;
	std::vector<vk::raii::DescriptorSet> m_glass_sets;
	/// Instance index and brick grid index per drawn glass brick
	std::vector<vma::raii::Buffer> m_glass_buffers;
	std::vector<GlassDraw> m_glass_draws;
	uint32_t m_glass_count = 0;
	/// Throttles the over limit warning
	std::chrono::steady_clock::time_point m_last_glass_warning;
	/// Hash of what built m_glass_draws, empty when it must rebuild
	std::optional<uint64_t> m_glass_key;
	/// Min xy max xy in NDC
	std::optional<glm::vec4> m_glass_screen_bounds;

	/// Every coarse grid fits the cell pass limits
	bool m_cells_fit = true;
	/// prepareInstances() from update() to prepare(); last so it joins before the members it writes are destroyed
	bool m_job_instanced = false;
	PrepareJob m_instance_job;
};

}

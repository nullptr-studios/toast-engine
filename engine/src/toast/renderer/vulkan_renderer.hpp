/// @file VulkanRenderer.hpp
/// @author dario
/// @date 16/05/2026

#pragma once

#include "toast/renderer/core/depth_convention.hpp"
#include "toast/renderer/core/descriptor_cache.hpp"
#include "toast/renderer/core/gpu_sync.hpp"
#include "toast/renderer/core/gpu_timer.hpp"
#include "toast/renderer/core/prepare_job.hpp"
#include "toast/renderer/core/vulkan_core.hpp"
#include "toast/renderer/debug/debug_draw.hpp"
#include "toast/renderer/gpu_types.hpp"
#include "toast/renderer/lighting/shadow_constants.hpp"
#include "toast/renderer/lighting/shadow_slots.hpp"
#include "toast/renderer/output/output_target_base.hpp"
#include "toast/renderer/passes/compute_pass_base.hpp"
#include "toast/renderer/passes/post_process_pass_base.hpp"
#include "toast/renderer/passes/render_pass_base.hpp"
#include "toast/renderer/render_frame.hpp"
#include "toast/renderer/resources/vulkan_mesh.hpp"
#include "toast/renderer/resources/vulkan_texture.hpp"
#include "toast/renderer/settings/gi_settings.hpp"
#include "toast/renderer/settings/post_process_params.hpp"
#include "toast/renderer/settings/post_process_settings.hpp"
#include "toast/renderer/shaders/shader_layout.hpp"
#include "toast/renderer/shaders/vulkan_pipeline.hpp"
#include "toast/renderer/voxel/voxel_blas_cache.hpp"
#include "toast/renderer/voxel/voxel_gpu_storage.hpp"
#include "toast/renderer/voxel/voxel_scene_patcher.hpp"
#include "toast/renderer/voxel/voxel_trace_scene.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <functional>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <semaphore>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <toast/assets/core_types.hpp>
#include <toast/assets/mesh.hpp>
#include <toast/assets/texture.hpp>
#include <toast/events/event.inl>
#include <toast/events/listener.hpp>
#include <toast/lock_profiling.hpp>
#include <toast/params/value.hpp>
#include <toast/voxel/assets/detail_texture.hpp>
#include <toast/world/gizmo_layout.hpp>
#include <tracy/TracyVulkan.hpp>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace assets {
class Material;
}

namespace toast {
class Camera;
class MeshNode;
class VoxelNode;
class Light;
class ReflectionProbe;
class IrradianceVolume;
class PostProcessVolume;
class FogVolume;
class INodeOwner;
class Node;
class Node3D;
}

namespace renderer {

class MaterialPass;
class ClusterLightingPass;
class ShadowPass;
class EnvironmentPass;
class ReflectionProbePass;
class DepthPrepass;
class SelectionOutline;
class SkinningPass;
class VoxelPass;
class DebrisPass;
class GiClipmapPass;
class TracedSpecularPass;
class TaaPass;
class RayTracingScene;
class SkinnedBlasPool;

class VulkanRenderer {
public:
	[[nodiscard]]
	static auto selectDepthFormat(const VulkanCore& core) -> vk::Format;

	static constexpr uint32_t k_frames_in_flight = 3;

	/// One drawing and one building
	static constexpr uint8_t k_render_frames = 2;
	/// waitForOutputImage rounds of about 8 ms before a snapshot is dropped
	static constexpr uint32_t k_output_acquire_attempts = 12;

	struct FrameContext {
		vk::raii::CommandBuffer command_buffer = nullptr;
		vk::raii::Semaphore image_available = nullptr;
		vk::raii::Fence in_flight = nullptr;
		uint32_t last_image_index = 0;
		/// Its fence is the submit thread's until m_submits_done reaches this
		uint64_t submit_sequence = 0;
		bool has_submitted = false;
		bool was_probe_capture = false;

		std::vector<vma::raii::Buffer> blas_scratch;

		/// Released once this frame fence was waited on again
		std::vector<std::shared_ptr<void>> retired;
	};

	using UIFrameBuilder = std::function<void(RenderFrame&)>;

	void setUIFrameBuilder(UIFrameBuilder builder) { m_ui_frame_builder = std::move(builder); }

	VulkanRenderer(const VulkanCore& core, std::unique_ptr<IOutputTarget> output_target) noexcept;

	~VulkanRenderer();

	VulkanRenderer(const VulkanRenderer&) = delete;
	auto operator=(const VulkanRenderer&) -> VulkanRenderer& = delete;
	VulkanRenderer(VulkanRenderer&&) = delete;
	auto operator=(VulkanRenderer&&) -> VulkanRenderer& = delete;

	void start() noexcept;

	[[nodiscard]]
	auto getCurrentFrameBuild() noexcept -> RenderFrame& {
		return m_render_frames[m_write_index];
	}

	void submitFrame() noexcept;

	/// For the next frame when called before frame construction begins
	void queueDebugLine(glm::vec3 a, glm::vec3 b, glm::vec4 color);

	/// Tick thread before input is polled
	void waitForFrameSlot() noexcept;

	void tick(float time) noexcept;

	void registerMeshNodeProxy(toast::MeshNode* node);
	void registerDebugDraw(toast::Node3D* node, void (*draw)(toast::Node3D&));
	void unregisterDebugDraw(toast::Node3D* node);

	void unregisterMeshNodeProxy(toast::MeshNode* node);

	void registerVoxelNodeProxy(toast::VoxelNode* node);

	void unregisterVoxelNodeProxy(toast::VoxelNode* node);

	void registerLightNodeProxy(toast::Light* node);

	void unregisterLightNodeProxy(toast::Light* node);

	void registerCameraNodeProxy(toast::Camera* node);

	void unregisterCameraNodeProxy(toast::Camera* node);

	void registerReflectionProbeProxy(toast::ReflectionProbe* node);

	void unregisterReflectionProbeProxy(toast::ReflectionProbe* node);

	void registerIrradianceVolumeProxy(toast::IrradianceVolume* node);

	void registerPostProcessVolumeProxy(toast::PostProcessVolume* node);

	void unregisterPostProcessVolumeProxy(toast::PostProcessVolume* node);

	void registerFogVolumeProxy(toast::FogVolume* node);

	void unregisterFogVolumeProxy(toast::FogVolume* node);

	void unregisterIrradianceVolumeProxy(toast::IrradianceVolume* node);

private:
	void cancelIrradianceBake();

public:
	/// 0 or negative is uncapped
	void setFrameRateLimit(double max_fps) noexcept { m_frame_rate_limit_hz.store(max_fps, std::memory_order_relaxed); }

	[[nodiscard]]
	auto frameRateLimit() const noexcept -> double {
		return m_frame_rate_limit_hz.load(std::memory_order_relaxed);
	}

	static constexpr double k_background_frame_rate_limit = 30.0;

	/// Keeps at most one frame queued on the GPU behind the one being recorded
	void setLowLatency(bool enabled) noexcept { m_low_latency.store(enabled, std::memory_order_relaxed); }

	/// False repeats the last frame instead of waiting for a new one
	void setClampToSimulation(bool clamp) noexcept { m_clamp_to_simulation.store(clamp, std::memory_order_relaxed); }

	[[nodiscard]]
	auto clampToSimulation() const noexcept -> bool {
		return m_clamp_to_simulation.load(std::memory_order_relaxed);
	}

	void setDebugWindowsVisible(bool visible) noexcept { m_debug_windows_visible.store(visible, std::memory_order_relaxed); }

	[[nodiscard]]
	auto debugWindowsVisible() const noexcept -> bool {
		return m_debug_windows_visible.load(std::memory_order_relaxed);
	}

	void setDebugOverlayInGame(bool visible) noexcept { m_debug_overlay_in_game.store(visible, std::memory_order_relaxed); }

	[[nodiscard]]
	auto debugOverlayInGame() const noexcept -> bool {
		return m_debug_overlay_in_game.load(std::memory_order_relaxed);
	}

	/// Main thread only, once per tick
	void setGameView(bool game_view);

	/// ImGui draws nothing while a game camera is live unless shown in game
	[[nodiscard]]
	auto debugOverlayHidden() const noexcept -> bool {
		return m_game_view.load(std::memory_order_relaxed) && !debugOverlayInGame();
	}

	[[nodiscard]]
	auto debugOverlayOwnsCursor() const noexcept -> bool {
		return m_debug_overlay_owns_cursor.load(std::memory_order_acquire);
	}

	void setApplicationFocused(bool focused) noexcept { m_application_focused.store(focused, std::memory_order_relaxed); }

	[[nodiscard]]
	auto applicationFocused() const noexcept -> bool {
		return m_application_focused.load(std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto effectiveFrameRateLimit() const noexcept -> double {
		const double user_limit = frameRateLimit();
		if (applicationFocused()) {
			return user_limit;
		}
		return user_limit > 0.0 && user_limit < k_background_frame_rate_limit ? user_limit : k_background_frame_rate_limit;
	}

	void setRenderingPaused(bool paused) noexcept;

	[[nodiscard]]
	auto renderingPaused() const noexcept -> bool {
		return m_rendering_paused.load(std::memory_order_relaxed);
	}

	void stop();

	void addRenderPass(std::unique_ptr<IRenderPass> pass);

	/// Thread safe and frees the pass once no frame in flight still uses it
	void removeRenderPass(const IRenderPass* pass);

	void addComputePass(std::unique_ptr<IComputePass> pass);

	/// Runs in registration order
	void addPostProcessPass(std::unique_ptr<IPostProcessPass> pass);

	auto setPostProcessPassEnabled(std::string_view name, bool enabled) -> bool;

	[[nodiscard]]
	auto isPostProcessPassEnabled(std::string_view name) const -> bool;

	/// Render thread SSR settings of the frame being rendered with the preset reach override applied
	[[nodiscard]]
	auto ssrSettings() const -> PostProcessSettings::Ssr;

	[[nodiscard]]
	auto getSceneColorFormat() const noexcept -> vk::Format {
		return m_scene_color_format;
	}

	[[nodiscard]]
	auto getSceneColorView() const noexcept -> vk::ImageView {
		return m_scene_color.view.has_value() ? **m_scene_color.view : vk::ImageView {};
	}

	[[nodiscard]]
	auto getSceneColorImage() const noexcept -> vk::Image {
		return m_scene_color.state.image;
	}

	/// xyz world normal w roughness

	void setVoxelDetailTexture(assets::Handle<assets::DetailTexture> detail);
	void setVoxelDetailPreview(assets::Handle<assets::DetailTexture> detail);
	void updateVoxelDetailArray();

	/// The library once uploaded and else a neutral two layer array
	[[nodiscard]]
	auto voxelDetailView() const -> vk::ImageView;

	[[nodiscard]]
	auto voxelDetailSampler() const noexcept -> vk::Sampler {
		return *m_detail_sampler;
	}

	/// Normal before glass wrote its own, the final normal when no backdrop was copied
	[[nodiscard]]
	auto getOpaqueNormalView() const noexcept -> vk::ImageView {
		return m_glass_backdrop_captured && m_glass_backdrop_normal.view ? **m_glass_backdrop_normal.view : getSceneNormalView();
	}

	[[nodiscard]]
	auto getSceneNormalView() const noexcept -> vk::ImageView {
		return m_scene_normal.view.has_value() ? **m_scene_normal.view : vk::ImageView {};
	}

	[[nodiscard]]
	auto getSceneIndirectView() const noexcept -> vk::ImageView {
		return m_scene_indirect.view.has_value() ? **m_scene_indirect.view : vk::ImageView {};
	}

	/// Only written on frames ssrFrame() is true
	[[nodiscard]]
	auto getSceneAmbientSpecularView() const noexcept -> vk::ImageView {
		return m_scene_ambient_specular.view.has_value() ? **m_scene_ambient_specular.view : vk::ImageView {};
	}

	[[nodiscard]]
	auto getSceneMotionView() const noexcept -> vk::ImageView {
		return m_scene_motion.view.has_value() ? **m_scene_motion.view : vk::ImageView {};
	}

	[[nodiscard]]
	auto getVoxelAlbedoView() const noexcept -> vk::ImageView {
		return m_voxel_albedo.view.has_value() ? **m_voxel_albedo.view : vk::ImageView {};
	}

	[[nodiscard]]
	auto getVoxelMaterialView() const noexcept -> vk::ImageView {
		return m_voxel_material.view.has_value() ? **m_voxel_material.view : vk::ImageView {};
	}

	/// Face normal bent by the palette detail bump, the face normal itself where there is none
	[[nodiscard]]
	auto getVoxelDetailNormalView() const noexcept -> vk::ImageView {
		return m_voxel_detail_normal.view.has_value() ? **m_voxel_detail_normal.view : vk::ImageView {};
	}

	/// Holds flat face normals not the rounded scene normal ones
	[[nodiscard]]
	auto getVoxelFaceNormalView() const noexcept -> vk::ImageView {
		return m_voxel_face_normal.view.has_value() ? **m_voxel_face_normal.view : vk::ImageView {};
	}

	[[nodiscard]]
	auto getVoxelGiView() const noexcept -> vk::ImageView {
		return m_voxel_gi.view.has_value() ? **m_voxel_gi.view : vk::ImageView {};
	}

	[[nodiscard]]
	auto getVoxelAmbientOcclusionView() const noexcept -> vk::ImageView {
		return m_voxel_ao.view.has_value() ? **m_voxel_ao.view : vk::ImageView {};
	}

	/// Marched and sampled diffuse over albedo before denoising
	[[nodiscard]]
	auto getVoxelNoisyDiffuseView() const noexcept -> vk::ImageView {
		return m_voxel_noisy_diffuse.view.has_value() ? **m_voxel_noisy_diffuse.view : vk::ImageView {};
	}

	/// Denoised clipmap GI the voxel composite wrote with alpha 1 and 0 where SSAO keeps reading the scene indirect
	[[nodiscard]]
	auto getVoxelDenoisedIndirectView() const noexcept -> vk::ImageView {
		return m_voxel_denoised_indirect.view.has_value() ? **m_voxel_denoised_indirect.view : vk::ImageView {};
	}

	/// Whether this frame's voxel denoise composite wrote getVoxelDenoisedIndirectView
	[[nodiscard]]
	auto voxelDenoisedIndirectFrame() const noexcept -> bool {
		return m_voxel_denoised_indirect_frame;
	}

	[[nodiscard]]
	auto getVoxelNoisySpecularView() const noexcept -> vk::ImageView {
		return m_voxel_noisy_specular.view.has_value() ? **m_voxel_noisy_specular.view : vk::ImageView {};
	}

	/// Last frame's reservoirs that this frame's voxel lighting reads
	[[nodiscard]]
	auto getVoxelPreviousReservoirView() const noexcept -> vk::ImageView {
		const auto& target = m_voxel_reservoirs[1 - m_voxel_reservoir_parity];
		return target.view.has_value() ? **target.view : vk::ImageView {};
	}

	/// This frame's reservoirs before the spatial pass merges them
	[[nodiscard]]
	auto getVoxelCandidateReservoirView() const noexcept -> vk::ImageView {
		return m_voxel_candidate_reservoirs.view.has_value() ? **m_voxel_candidate_reservoirs.view : vk::ImageView {};
	}

	/// The previous reservoirs were written by the frame right before this one
	[[nodiscard]]
	auto voxelReservoirHistory() const noexcept -> bool {
		return m_voxel_reservoir_history;
	}

	/// Edge rounding radius in voxels where 0 keeps the flat face normals
	void setVoxelCellBoxes(bool enabled) noexcept { m_voxel_cell_boxes.store(enabled, std::memory_order_relaxed); }

	void setVoxelOcclusion(bool enabled) noexcept { m_voxel_occlusion.store(enabled, std::memory_order_relaxed); }

	void setVoxelMeshShaders(bool enabled) noexcept { m_voxel_mesh_shaders.store(enabled, std::memory_order_relaxed); }

	/// Share of listed cells occlusion must hide to stay on where 0 never idles it
	void setVoxelOcclusionMinHidden(float share) noexcept { m_voxel_occlusion_min_hidden.store(share, std::memory_order_relaxed); }

	/// Frames occlusion stays off once it hid too little before it measures again
	void setVoxelOcclusionIdleFrames(uint32_t frames) noexcept {
		m_voxel_occlusion_idle_frames.store(frames, std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto voxelOcclusionMinHidden() const noexcept -> float {
		return m_voxel_occlusion_min_hidden.load(std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto voxelOcclusionIdleFrames() const noexcept -> uint32_t {
		return m_voxel_occlusion_idle_frames.load(std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto voxelMeshShaders() const noexcept -> bool {
		return m_voxel_mesh_shaders.load(std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto voxelOcclusion() const noexcept -> bool {
		return m_voxel_occlusion.load(std::memory_order_relaxed);
	}

	/// Smallest on screen voxel size in pixels that is rasterized instead of marched and 0 marches everything
	void setVoxelRasterPixels(float pixels) noexcept {
		m_voxel_raster_pixels.store(std::max(pixels, 0.0f), std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto voxelRasterPixels() const noexcept -> float {
		return m_voxel_raster_pixels.load(std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto voxelCellBoxes() const noexcept -> bool {
		return m_voxel_cell_boxes.load(std::memory_order_relaxed);
	}

	/// Candidates the voxel lighting resamples among the froxel's sampled lights
	void setVoxelLightCandidates(uint32_t count) noexcept { m_voxel_light_candidates.store(count, std::memory_order_relaxed); }

	[[nodiscard]]
	auto voxelLightCandidates() const noexcept -> uint32_t {
		return m_voxel_light_candidates.load(std::memory_order_relaxed);
	}

	/// Traced ambient occlusion on voxel pixels in place of SSAO
	void setVoxelAmbientRays(bool enabled) noexcept { m_voxel_ambient_rays.store(enabled, std::memory_order_relaxed); }

	[[nodiscard]]
	auto voxelAmbientRays() const noexcept -> bool {
		return m_voxel_ambient_rays.load(std::memory_order_relaxed);
	}

	void setVoxelAmbientRayQuery(bool enabled) noexcept { m_voxel_ambient_ray_query.store(enabled, std::memory_order_relaxed); }

	[[nodiscard]]
	auto voxelAmbientRayQuery() const noexcept -> bool {
		return m_voxel_ambient_ray_query.load(std::memory_order_relaxed);
	}

	void setVoxelAmbientReach(float meters) noexcept {
		m_voxel_ambient_reach.store(std::max(meters, 0.0f), std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto voxelAmbientReach() const noexcept -> float {
		return m_voxel_ambient_reach.load(std::memory_order_relaxed);
	}

	void setVolumetrics(bool enabled) noexcept { m_volumetrics.store(enabled, std::memory_order_relaxed); }

	[[nodiscard]]
	auto volumetrics() const noexcept -> bool {
		return m_volumetrics.load(std::memory_order_relaxed);
	}

	void setVolumetricSteps(uint32_t steps) noexcept { m_volumetric_steps.store(std::max(steps, 1u), std::memory_order_relaxed); }

	static constexpr uint32_t k_volumetric_quality_custom = 4;

	void setVolumetricQuality(uint32_t level) noexcept {
		m_volumetric_quality.store(std::min(level, k_volumetric_quality_custom), std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto volumetricQuality() const noexcept -> uint32_t {
		return m_volumetric_quality.load(std::memory_order_relaxed);
	}

	void setVolumetricLights(uint32_t count) noexcept { m_volumetric_lights.store(count, std::memory_order_relaxed); }

	[[nodiscard]]
	auto volumetricLights() const noexcept -> uint32_t {
		return m_volumetric_lights.load(std::memory_order_relaxed);
	}

	void setVolumetricLightShadows(bool enabled) noexcept { m_volumetric_light_shadows.store(enabled, std::memory_order_relaxed); }

	[[nodiscard]]
	auto volumetricLightShadows() const noexcept -> bool {
		return m_volumetric_light_shadows.load(std::memory_order_relaxed);
	}

	void setVolumetricQuarterResolution(bool quarter) noexcept { m_volumetric_quarter.store(quarter, std::memory_order_relaxed); }

	/// Meters fog volumes are marched to while height fog keeps its own Fog Distance
	void setVolumetricDistance(float meters) noexcept {
		m_volumetric_distance.store(std::max(meters, 1.0f), std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto volumetricDistance() const noexcept -> float {
		return m_volumetric_distance.load(std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto volumetricQuarterResolution() const noexcept -> bool {
		return m_volumetric_quarter.load(std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto volumetricSteps() const noexcept -> uint32_t {
		return m_volumetric_steps.load(std::memory_order_relaxed);
	}

	void setVoxelTracedSpecular(bool enabled) noexcept { m_voxel_traced_specular.store(enabled, std::memory_order_relaxed); }

	[[nodiscard]]
	auto voxelTracedSpecular() const noexcept -> bool {
		return m_voxel_traced_specular.load(std::memory_order_relaxed);
	}

	/// Rougher voxels keep the environment specular
	void setVoxelSpecularRoughness(float roughness) noexcept {
		m_voxel_specular_roughness.store(std::clamp(roughness, 0.0f, 1.0f), std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto voxelSpecularRoughness() const noexcept -> float {
		return m_voxel_specular_roughness.load(std::memory_order_relaxed);
	}

	void setVoxelSpecularHitLights(bool enabled) noexcept { m_voxel_specular_hit_lights.store(enabled, std::memory_order_relaxed); }

	/// Off screen reflection hits take a local light with its shadow ray on top of the sun and GI
	[[nodiscard]]
	auto voxelSpecularHitLights() const noexcept -> bool {
		return m_voxel_specular_hit_lights.load(std::memory_order_relaxed);
	}

	void setVoxelSpecularReach(float meters) noexcept {
		m_voxel_specular_reach.store(std::max(meters, 0.1f), std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto voxelSpecularReach() const noexcept -> float {
		return m_voxel_specular_reach.load(std::memory_order_relaxed);
	}

	void setVoxelGlassLitSurfaces(uint32_t surfaces) noexcept {
		m_voxel_glass_lit_surfaces.store(surfaces, std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto voxelGlassLitSurfaces() const noexcept -> uint32_t {
		return m_voxel_glass_lit_surfaces.load(std::memory_order_relaxed);
	}

	/// Scale bloom and lens flares put on the light behind glass so emissives the glass dims still glow
	void setGlassGlowScale(float scale) noexcept { m_glass_glow_scale.store(std::max(scale, 0.0f), std::memory_order_relaxed); }

	[[nodiscard]]
	auto glassGlowScale() const noexcept -> float {
		return m_glass_glow_scale.load(std::memory_order_relaxed);
	}

	/// Meters past which outside glass bricks shade at 2x2 where the device supports a pipeline shading rate, 0 never
	void setVoxelGlassCoarseDistance(float meters) noexcept {
		m_voxel_glass_coarse_distance.store(std::max(meters, 0.0f), std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto voxelGlassCoarseDistance() const noexcept -> float {
		return m_voxel_glass_coarse_distance.load(std::memory_order_relaxed);
	}

	/// Glass adds a heat colour per pixel for what it cost instead of drawing itself
	void setGlassCostView(bool enabled) noexcept { m_glass_cost_view.store(enabled, std::memory_order_relaxed); }

	[[nodiscard]]
	auto glassCostView() const noexcept -> bool {
		return m_glass_cost_view.load(std::memory_order_relaxed);
	}

	/// Meters glass SSR and traced reflections reach at most
	void setVoxelGlassReflectionReach(float meters) noexcept {
		m_voxel_glass_reflection_reach.store(std::max(meters, 0.0f), std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto voxelGlassReflectionReach() const noexcept -> float {
		return m_voxel_glass_reflection_reach.load(std::memory_order_relaxed);
	}

	/// SSR settings for the linear glass march with the reach capped at voxelGlassReflectionReach and the steps spread over it
	[[nodiscard]]
	auto glassSsrSettings() const -> PostProcessSettings::Ssr {
		auto settings = ssrSettings();
		const float reach = std::min(settings.stride * static_cast<float>(settings.max_steps), voxelGlassReflectionReach());
		settings.stride = settings.max_steps > 0 ? reach / static_cast<float>(settings.max_steps) : settings.stride;
		return settings;
	}

	[[nodiscard]]
	auto hdrOutput() const -> bool {
		return m_output_target != nullptr && m_output_target->isHdr();
	}

	/// scRGB where 1.0 is 80 nits
	void setDisplayHdr(float sdr_white, float headroom) noexcept {
		m_display_sdr_white.store(std::max(sdr_white, 1.0f), std::memory_order_relaxed);
		m_display_hdr_headroom.store(std::max(headroom, 1.0f), std::memory_order_relaxed);
	}

	/// Zero follows the display
	void setHdrNits(float paper_white, float peak) noexcept {
		m_hdr_paper_white_nits.store(std::max(paper_white, 0.0f), std::memory_order_relaxed);
		m_hdr_peak_nits.store(std::max(peak, 0.0f), std::memory_order_relaxed);
	}

	/// scRGB multiplier of SDR 1.0
	[[nodiscard]]
	auto hdrPaperWhiteScale() const -> float {
		const float nits = m_hdr_paper_white_nits.load(std::memory_order_relaxed);
		return nits > 0.0f ? nits / 80.0f : m_display_sdr_white.load(std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto hdrPeakScale() const -> float {
		const float nits = m_hdr_peak_nits.load(std::memory_order_relaxed);
		const float headroom = m_display_hdr_headroom.load(std::memory_order_relaxed);
		constexpr float k_unknown_peak = 1000.0f / 80.0f;
		const float display = headroom > 1.05f ? m_display_sdr_white.load(std::memory_order_relaxed) * headroom : k_unknown_peak;
		return std::max(nits > 0.0f ? nits / 80.0f : display, hdrPaperWhiteScale() * 1.25f);
	}

	/// Overrides the Voxel Shadows mode of every light
	void setVoxelShadowMapsOnly(bool enabled) noexcept { m_voxel_shadow_maps_only.store(enabled, std::memory_order_relaxed); }

	[[nodiscard]]
	auto voxelShadowMapsOnly() const noexcept -> bool {
		return m_voxel_shadow_maps_only.load(std::memory_order_relaxed);
	}

	/// Share of the frame the shutter stays open
	void setMotionBlurStrength(float strength) noexcept {
		m_motion_blur_strength.store(std::clamp(strength, 0.0f, 2.0f), std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto motionBlurStrength() const noexcept -> float {
		return m_motion_blur_strength.load(std::memory_order_relaxed);
	}

	/// Longest blur as a share of the screen height
	void setMotionBlurMaxLength(float share) noexcept {
		m_motion_blur_max_length.store(std::clamp(share, 0.001f, 0.5f), std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto motionBlurMaxLength() const noexcept -> float {
		return m_motion_blur_max_length.load(std::memory_order_relaxed);
	}

	void setMotionBlurSamples(uint32_t samples) noexcept {
		m_motion_blur_samples.store(std::clamp(samples, 2u, 32u), std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto motionBlurSamples() const noexcept -> uint32_t {
		return m_motion_blur_samples.load(std::memory_order_relaxed);
	}

	/// Zero steps keep the post process volume values
	void setSsrOverride(float reach, uint32_t steps) noexcept {
		m_ssr_reach.store(std::max(reach, 0.0f), std::memory_order_relaxed);
		m_ssr_steps.store(steps, std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto ssrOverrideReach() const noexcept -> float {
		return m_ssr_reach.load(std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto ssrOverrideSteps() const noexcept -> uint32_t {
		return m_ssr_steps.load(std::memory_order_relaxed);
	}

	void setVoxelGlassShadows(bool enabled) noexcept { m_voxel_glass_shadows.store(enabled, std::memory_order_relaxed); }

	[[nodiscard]]
	auto voxelGlassShadows() const noexcept -> bool {
		return m_voxel_glass_shadows.load(std::memory_order_relaxed);
	}

	void setVoxelGlassShadowReach(uint32_t meters) noexcept {
		m_voxel_glass_shadow_reach.store(std::max(meters, 1u), std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto voxelGlassShadowReach() const noexcept -> uint32_t {
		return m_voxel_glass_shadow_reach.load(std::memory_order_relaxed);
	}

	/// Scene colour copied after the sky that glass reflections and bloom read behind glass
	[[nodiscard]]
	auto getGlassBackdropView() const noexcept -> vk::ImageView {
		return m_glass_backdrop.view ? **m_glass_backdrop.view : vk::ImageView {};
	}

	[[nodiscard]]
	auto getGlassMaskView() const noexcept -> vk::ImageView {
		return m_glass_mask.view ? **m_glass_mask.view : vk::ImageView {};
	}

	[[nodiscard]]
	auto getGlassBackdropDepthView() const noexcept -> vk::ImageView {
		return m_glass_backdrop_depth.view ? **m_glass_backdrop_depth.view : vk::ImageView {};
	}

	/// Nearest voxel glass surface over the opaque depth, valid on frames the glass pre-pass ran
	[[nodiscard]]
	auto getGlassNearestDepthView() const noexcept -> vk::ImageView {
		return m_glass_nearest_depth.view ? **m_glass_nearest_depth.view : vk::ImageView {};
	}

	[[nodiscard]]
	auto getGlassNearestNormalView() const noexcept -> vk::ImageView {
		return m_glass_nearest_normal.view ? **m_glass_nearest_normal.view : vk::ImageView {};
	}

	[[nodiscard]]
	auto getGlassNearestMotionView() const noexcept -> vk::ImageView {
		return m_glass_nearest_motion.view ? **m_glass_nearest_motion.view : vk::ImageView {};
	}

	/// Depth before glass so GI and reflections see behind a pane and the final depth when no backdrop was copied
	[[nodiscard]]
	auto getOpaqueDepthView() const noexcept -> vk::ImageView {
		return m_glass_backdrop_captured && m_glass_backdrop_depth.view ? **m_glass_backdrop_depth.view : getDepthView();
	}

	/// Meters a marched sun ray travels before it counts as lit
	void setVoxelSunReach(uint32_t meters) noexcept { m_voxel_sun_reach.store(meters, std::memory_order_relaxed); }

	[[nodiscard]]
	auto voxelSunReach() const noexcept -> uint32_t {
		return m_voxel_sun_reach.load(std::memory_order_relaxed);
	}

	/// Off keeps every volume on the unit box BLAS so the two can be compared
	void setVoxelTraceBricks(bool enabled) noexcept { m_voxel_trace_bricks.store(enabled, std::memory_order_relaxed); }

	[[nodiscard]]
	auto voxelTraceBricks() const noexcept -> bool {
		return m_voxel_trace_bricks.load(std::memory_order_relaxed);
	}

	void setVoxelBlasBudget(uint32_t bricks) noexcept { m_voxel_blas_budget.store(bricks, std::memory_order_relaxed); }

	[[nodiscard]]
	auto voxelBlasBudget() const noexcept -> uint32_t {
		return m_voxel_blas_budget.load(std::memory_order_relaxed);
	}

	/// Meters per cell of the grid marched rays walk without ray queries
	void setVoxelTraceCellSize(float meters) noexcept {
		m_voxel_trace_cell_size.store(std::max(meters, 0.25f), std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto voxelTraceCellSize() const noexcept -> float {
		return m_voxel_trace_cell_size.load(std::memory_order_relaxed);
	}

	/// Nearest drawn voxel instances a marched shadow ray tests
	void setVoxelShadowInstances(uint32_t count) noexcept { m_voxel_shadow_instances.store(count, std::memory_order_relaxed); }

	[[nodiscard]]
	auto voxelShadowInstances() const noexcept -> uint32_t {
		return m_voxel_shadow_instances.load(std::memory_order_relaxed);
	}

	/// Left in eDepthReadOnlyOptimal
	[[nodiscard]]
	auto getDepthView() const noexcept -> vk::ImageView {
		return m_depth_resources.view.has_value() ? **m_depth_resources.view : vk::ImageView {};
	}

	/// For a pass that needs another layout briefly and restores the tracked usage
	[[nodiscard]]
	auto getDepthState() const noexcept -> const sync::ImageState& {
		return m_depth_resources.state;
	}

	[[nodiscard]]
	auto getDepthFormat() const noexcept -> vk::Format {
		return m_depth_format;
	}

	[[nodiscard]]
	auto getOverlayDepthView() const noexcept -> vk::ImageView {
		return m_output_depth.view.has_value() ? **m_output_depth.view : getDepthView();
	}

	struct PassInfo {
		std::string name;
		bool enabled = true;
	};

	[[nodiscard]]
	auto listPasses() -> std::vector<PassInfo>;

	void setPassEnabled(std::string_view name, bool enabled);

	[[nodiscard]]
	auto getDefaultTextureView() const noexcept -> vk::ImageView {
		return m_default_texture.getView();
	}

	[[nodiscard]]
	auto getFailsafeTextureView(bool has_reference, const VulkanTexture* texture) const noexcept -> vk::ImageView;

	[[nodiscard]]
	auto getFailsafeSampler() const noexcept -> vk::Sampler {
		return *m_failsafe_sampler;
	}

	[[nodiscard]]
	auto getDefaultBlackTextureView() const noexcept -> vk::ImageView {
		return m_default_black_texture.getView();
	}

	[[nodiscard]]
	auto getDefaultNormalTextureView() const noexcept -> vk::ImageView {
		return m_default_normal_texture.getView();
	}

	[[nodiscard]]
	auto getDefaultSampler() const noexcept -> vk::Sampler {
		return *m_default_sampler;
	}

	[[nodiscard]]
	auto getDefaultShadowMapView() const noexcept -> vk::ImageView {
		return *m_default_shadow_view;
	}

	[[nodiscard]]
	auto getDefaultShadowSampler() const noexcept -> vk::Sampler {
		return *m_default_shadow_sampler;
	}

	[[nodiscard]]
	auto getDefaultCubeView() const noexcept -> vk::ImageView {
		return *m_default_cube_view;
	}

	void applyResize(vk::Extent2D extent);

	void queueResourceUpload(std::unique_ptr<PendingResourceUpload> upload);

	[[nodiscard]]
	auto getFrameUBORes(uint32_t current_frame) const -> const FrameResources* {
		return &m_frame_ubo_res[current_frame];
	}

	[[nodiscard]]
	auto getInstanceBuffer(uint32_t frame_index) const -> vk::Buffer {
		return frame_index < m_instance_res.size() && m_instance_res[frame_index].gpu_buffer.has_value()
		           ? **m_instance_res[frame_index].gpu_buffer
							 : vk::Buffer {};
	}

	[[nodiscard]]
	auto getShadowInstanceBuffer(uint32_t frame_index) const -> vk::Buffer {
		return frame_index < m_shadow_instance_res.size() && m_shadow_instance_res[frame_index].gpu_buffer.has_value()
		           ? **m_shadow_instance_res[frame_index].gpu_buffer
							 : vk::Buffer {};
	}

	[[nodiscard]]
	/// renderer::blue_noise::generatePacked texels bound to lighting.slang gBlueNoise
	[[nodiscard]]
	auto getBlueNoiseBuffer() const -> vk::Buffer {
		return m_blue_noise_buffer.has_value() ? **m_blue_noise_buffer : vk::Buffer {};
	}

	/// fog_media.slang gFogVolumes
	auto getFogVolumeBuffer(uint32_t frame_index) const -> vk::Buffer {
		return frame_index < m_fog_volume_res.size() && m_fog_volume_res[frame_index].gpu_buffer.has_value()
		           ? **m_fog_volume_res[frame_index].gpu_buffer
							 : vk::Buffer {};
	}

	auto getJointMatrixBuffer(uint32_t frame_index) const -> vk::Buffer {
		return frame_index < m_joint_matrix_res.size() && m_joint_matrix_res[frame_index].gpu_buffer.has_value()
		           ? **m_joint_matrix_res[frame_index].gpu_buffer
							 : vk::Buffer {};
	}

	[[nodiscard]]
	auto getDescriptorPoolHandle() const noexcept -> vk::DescriptorPool {
		return *m_descriptor_pool;
	}

	void setClusterLightingPass(const ClusterLightingPass* pass) noexcept { m_cluster_lighting_pass = pass; }

	[[nodiscard]]
	auto getClusterLightingPass() const noexcept -> const ClusterLightingPass* {
		return m_cluster_lighting_pass;
	}

	void setShadowPass(const ShadowPass* pass) noexcept { m_shadow_pass = pass; }

	[[nodiscard]]
	auto getShadowPass() const noexcept -> const ShadowPass* {
		return m_shadow_pass;
	}

	void setEnvironmentPass(EnvironmentPass* pass) noexcept { m_environment_pass = pass; }

	/// The Renderer Settings map, used whenever no enabled AmbientLight carries its own. Applied on the next tick
	void setGlobalEnvironmentMap(std::string uri) {
		std::scoped_lock lock(m_environment_mutex);
		m_global_environment_uri = std::move(uri);
	}

	[[nodiscard]]
	auto getEnvironmentPass() const noexcept -> const EnvironmentPass* {
		return m_environment_pass;
	}

	/// Still registered with addRenderPass so it lists and toggles like any pass
	void setVoxelPass(VoxelPass* pass) noexcept { m_voxel_pass = pass; }

	void setDebrisPass(DebrisPass* pass) noexcept { m_debris_pass = pass; }

	[[nodiscard]]
	auto getDebrisPass() const noexcept -> const DebrisPass* {
		return m_debris_pass;
	}

	void setGiClipmapPass(GiClipmapPass* pass) noexcept { m_gi_clipmap_pass = pass; }

	[[nodiscard]]
	auto giClipmapPass() const noexcept -> GiClipmapPass* {
		return m_gi_clipmap_pass;
	}

	/// Still registered with addPostProcessPass so it runs in the post chain
	void setTracedSpecularPass(TracedSpecularPass* pass) noexcept { m_traced_specular_pass = pass; }

	void setTaaPass(TaaPass* pass) noexcept { m_taa_pass = pass; }

	/// Render thread before TaaPass records and null on a camera cut or without TAA
	[[nodiscard]]
	auto previousResolvedColour() const noexcept -> vk::ImageView;

	/// Render thread whether voxel lighting left the environment specular of traced pixels to the traced specular pass
	[[nodiscard]]
	auto tracedSpecularFrame() const noexcept -> bool {
		return m_traced_specular_frame;
	}

	[[nodiscard]]
	auto ssrFrame() const noexcept -> bool {
		return m_ssr_frame;
	}

	[[nodiscard]]
	auto glassBackdropCaptured() const noexcept -> bool {
		return m_glass_backdrop_captured;
	}

	[[nodiscard]]
	auto giSettings() noexcept -> GiSettings& {
		return m_gi_settings;
	}

	[[nodiscard]]
	auto giSettings() const noexcept -> const GiSettings& {
		return m_gi_settings;
	}

	[[nodiscard]]
	auto voxelCollisionWorld() const -> std::shared_ptr<const VoxelCollisionWorld>;

	void setReflectionProbePass(ReflectionProbePass* pass) noexcept { m_reflection_probe_pass = pass; }

	[[nodiscard]]
	auto getReflectionProbePass() const noexcept -> ReflectionProbePass* {
		return m_reflection_probe_pass;
	}

	void requestReflectionProbeBake() noexcept { m_probe_bake_requested.store(true, std::memory_order_release); }

	void requestIrradianceBake() noexcept { m_irradiance_bake_requested.store(true, std::memory_order_release); }

	[[nodiscard]]
	auto getIrradianceProbeCount() const noexcept -> uint32_t {
		return m_irradiance_probe_total;
	}

	[[nodiscard]]
	auto getStaleIrradianceVolumeCount() const noexcept -> uint32_t {
		return m_irradiance_stale_count.load(std::memory_order_relaxed);
	}

#if defined(TOAST_DEV_TOOLS)
	[[nodiscard]]
	auto getOutOfOrderFrameCount() const noexcept -> uint32_t {
		return m_out_of_order_frames.load(std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto getSkippedBuildCount() const noexcept -> uint32_t {
		return m_skipped_builds.load(std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto getDroppedFrameCount() const noexcept -> uint32_t {
		return m_dropped_frames.load(std::memory_order_relaxed);
	}
#endif

	[[nodiscard]]
	auto getVisibleInstanceCount() const noexcept -> uint32_t {
		return m_visible_instance_count.load(std::memory_order_relaxed);
	}

	void setCullDebugDraw(bool enabled) noexcept { m_cull_debug_draw.store(enabled, std::memory_order_relaxed); }

	[[nodiscard]]
	auto getCullDebugDraw() const noexcept -> bool {
		return m_cull_debug_draw.load(std::memory_order_relaxed);
	}

	void setCullFreeze(bool frozen) noexcept { m_cull_freeze.store(frozen, std::memory_order_relaxed); }

	[[nodiscard]]
	auto getCullFreeze() const noexcept -> bool {
		return m_cull_freeze.load(std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto getStaleReflectionProbeCount() const noexcept -> uint32_t {
		return m_probe_stale_count.load(std::memory_order_relaxed);
	}

	void requestMaterialFrameSetRebuild();

	/// @warning Render thread only
	[[nodiscard]]
	auto getEnvironmentPassMutable() const noexcept -> EnvironmentPass* {
		return m_environment_pass;
	}

	[[nodiscard]]
	auto getRayTracingScene() const noexcept -> RayTracingScene* {
		return m_ray_tracing_scene.get();
	}

	[[nodiscard]]
	auto voxelTraceScene() const noexcept -> VoxelTraceScene* {
		return m_voxel_trace_scene.get();
	}

	/// Null without ray tracing
	[[nodiscard]]
	auto voxelBlasCache() const noexcept -> const VoxelBlasCache* {
		return m_voxel_blas_cache.get();
	}

	[[nodiscard]]
	auto getPrepassDrawnCount() const noexcept -> uint32_t;

	[[nodiscard]]
	auto getSkinningPass() const noexcept -> SkinningPass* {
		return m_skinning_pass.get();
	}

	[[nodiscard]]
	auto getPosedVertexBuffer(uint32_t frame_index) const -> vk::Buffer;

	[[nodiscard]]
	auto getSkinnedBlasPool() const noexcept -> SkinnedBlasPool* {
		return m_skinned_blas_pool.get();
	}

	[[nodiscard]]
	auto materialUsesCutout(assets::Material* material) const -> bool;

	[[nodiscard]]
	auto getReflectionProbePassMutable() const noexcept -> ReflectionProbePass* {
		return m_reflection_probe_pass;
	}

	void setActiveCamera(toast::Camera* camera);

	void setCameraOverride(toast::Camera* camera);

	void forgetCamera(const toast::Camera* camera);

	[[nodiscard]]
	auto getCore() -> const VulkanCore& {
		return *m_core;
	}

	[[nodiscard]]
	auto getActiveCamera() -> toast::Camera* {
		return m_camera;
	}

	void setGizmoState(const GizmoState& state) noexcept { m_gizmo_state = state; }

	/// Node rids whose meshes and voxels get the selection outline
	void setOutlinedNodes(std::vector<uint64_t> rids) noexcept {
		std::ranges::sort(rids);
		m_outlined_rids = std::move(rids);
	}

	[[nodiscard]]
	auto isNodeOutlined(uint64_t node_rid) const -> bool {
		return isOutlined(node_rid);
	}

	/// Returns once every frame handed to the submit thread reached the queue and was presented
	/// @note Never while holding graphicsSubmitMutex, the submit thread takes it
	void flushSubmissions();

	/// flushSubmissions then a device wait, for code about to free what recorded frames reference
	/// @note Off the render thread, hold pauseRecording first or the frame being recorded can still bind what is freed
	void waitGpuIdle();

	/// Waits for the render thread to finish the frame it is recording and keeps it from starting another while held
	/// A no-op on the render thread itself, which is never recording when its own code reaches this
	[[nodiscard]]
	auto pauseRecording() -> std::unique_lock<std::mutex> {
		if (std::this_thread::get_id() == m_render_thread.get_id()) {
			return {};
		}
		return std::unique_lock(m_record_mutex);
	}

	/// True once a frame was drawn without building any pipeline, the game window stays hidden until then
	[[nodiscard]]
	auto pipelinesSettled() const noexcept -> bool {
		return m_pipelines_settled.load(std::memory_order_acquire);
	}

	void setDebugDrawEnabled(bool enabled) noexcept { m_debug_draw_enabled.store(enabled, std::memory_order_relaxed); }

	[[nodiscard]]
	auto debugDrawEnabled() const noexcept -> bool {
		return m_debug_draw_enabled.load(std::memory_order_relaxed);
	}

#if defined(TOAST_DEV_TOOLS)
	struct PerfCounters {
		uint64_t ticks = 0;
		uint64_t frames_built = 0;
		uint64_t slot_wait_ns = 0;
		uint64_t draws = 0;
		uint64_t repeated_draws = 0;
		uint64_t draw_work_ns = 0;

		uint64_t upload_ns = 0;
		uint64_t gpu_wait_ns = 0;
		uint64_t acquire_ns = 0;
		uint64_t record_ns = 0;
		uint64_t submit_ns = 0;
		uint64_t present_ns = 0;
		uint64_t frame_wait_ns = 0;
		uint64_t pacing_ns = 0;
		uint64_t build_ns = 0;
	};

	[[nodiscard]]
	auto perfCounters() const noexcept -> PerfCounters {
		return {
		  .ticks = m_perf_ticks.load(std::memory_order_relaxed),
		  .frames_built = m_perf_frames_built.load(std::memory_order_relaxed),
		  .slot_wait_ns = m_perf_slot_wait_ns.load(std::memory_order_relaxed),
		  .draws = m_perf_draws.load(std::memory_order_relaxed),
		  .repeated_draws = m_perf_repeated_draws.load(std::memory_order_relaxed),
		  .draw_work_ns = m_perf_draw_work_ns.load(std::memory_order_relaxed),
		  .upload_ns = m_perf_upload_ns.load(std::memory_order_relaxed),
		  .gpu_wait_ns = m_perf_gpu_wait_ns.load(std::memory_order_relaxed),
		  .acquire_ns = m_perf_acquire_ns.load(std::memory_order_relaxed),
		  .record_ns = m_perf_record_ns.load(std::memory_order_relaxed),
		  .submit_ns = m_perf_submit_ns.load(std::memory_order_relaxed),
		  .present_ns = m_perf_present_ns.load(std::memory_order_relaxed),
		  .frame_wait_ns = m_perf_frame_wait_ns.load(std::memory_order_relaxed),
		  .pacing_ns = m_perf_pacing_ns.load(std::memory_order_relaxed),
		  .build_ns = m_perf_build_ns.load(std::memory_order_relaxed),
		};
	}
#endif

	struct UploadStats {
		uint32_t slots_in_flight = 0;
		uint32_t slot_count = 0;
		size_t waiting_jobs = 0;
		size_t batches_in_flight = 0;
		vk::DeviceSize host_bytes = 0;
		vk::DeviceSize host_budget = 0;
	};

	/// @note Render thread only
	[[nodiscard]]
	auto uploadStats() -> UploadStats;

	/// Signalled by every transfer submit so a submit needing an upload waits on its value
	[[nodiscard]]
	auto uploadTimeline() const noexcept -> vk::Semaphore {
		return *m_upload_timeline;
	}

	/// Render thread only
	[[nodiscard]]
	auto uploadTimelineValue() const noexcept -> uint64_t {
		return m_upload_timeline_value;
	}

	/// Render thread and frees @p object once the frame being recorded finished on the GPU
	void retire(std::shared_ptr<void> object);

	/// @note Render thread only
	[[nodiscard]]
	auto gpuTimer() const noexcept -> const GpuTimer* {
		return m_gpu_timer.get();
	}

	/// @note Render thread only
	[[nodiscard]]
	auto gpuTimer() noexcept -> GpuTimer* {
		return m_gpu_timer.get();
	}

	void setTracedShadowsEnabled(bool enabled) noexcept { m_traced_shadows_enabled.store(enabled, std::memory_order_relaxed); }

	[[nodiscard]]
	auto tracedShadowsEnabled() const noexcept -> bool {
		return m_traced_shadows_enabled.load(std::memory_order_relaxed);
	}

	void setTaaEnabled(bool enabled) noexcept { m_taa_enabled.store(enabled, std::memory_order_relaxed); }

	/// Recreates every target
	void setRenderScale(float scale);

	/// Thread safe and applied at the next tick
	void requestSettingValue(std::string path, toast::params::Value value);

	[[nodiscard]]
	auto renderScale() const noexcept -> float {
		return m_render_scale.load(std::memory_order_relaxed);
	}

	[[nodiscard]]
	auto renderExtent() const -> vk::Extent2D;

	[[nodiscard]]
	auto taaEnabled() const noexcept -> bool {
		return m_taa_enabled.load(std::memory_order_relaxed);
	}

	/// DLSS replaces the temporal resolve when it is available
	void setDlssRequested(bool requested) noexcept { m_dlss_requested.store(requested, std::memory_order_relaxed); }

	[[nodiscard]]
	auto dlssRequested() const noexcept -> bool {
		return m_dlss_requested.load(std::memory_order_relaxed);
	}

	/// Set by TaaPass after each record
	void setDlssActive(bool active) noexcept { m_dlss_active.store(active, std::memory_order_relaxed); }

	/// True while DLSS produced the last resolved frame
	[[nodiscard]]
	auto dlssActive() const noexcept -> bool {
		return m_dlss_active.load(std::memory_order_relaxed);
	}

	/// Why DLSS cannot run, empty when it can
	[[nodiscard]]
	auto dlssFailureReason() const -> std::string;

	/// Sharper material mips offset the lower render resolution so the temporal resolve recovers detail
	[[nodiscard]]
	auto materialMipBias() const noexcept -> float {
		const float scale_bias = std::log2(m_applied_render_scale.load(std::memory_order_relaxed));
		// NVIDIA's DLSS guidance is one level sharper than the resolution ratio
		if (dlssActive()) {
			return scale_bias - 1.0f;
		}
		return taaEnabled() ? scale_bias : 0.0f;
	}

	void setTaaHistoryWeight(float weight) noexcept { m_taa_history_weight.store(weight, std::memory_order_relaxed); }

	[[nodiscard]]
	auto taaHistoryWeight() const noexcept -> float {
		return m_taa_history_weight.load(std::memory_order_relaxed);
	}

	/// Sets a knob of the base grade that post process volumes blend over, by its path in post_process.schema.json
	/// ("bloom.strength"), clamped to the schema range. Safe from any thread
	/// @returns false when the name is unknown or not a scalar
	auto setPostProcessNumber(std::string_view name, float value) -> bool;

	auto setPostProcessColor(std::string_view name, const glm::vec3& value) -> bool;

	/// nullptr renders every owner. Main thread only
	void setRenderOwnerFilter(const toast::INodeOwner* owner) {
		if (m_render_owner_filter == owner) {
			return;
		}
		m_render_owner_filter = owner;
		cancelIrradianceBake();
	}

	void setSecondaryOwner(const toast::INodeOwner* owner, const glm::mat4& transform, const toast::Node* hidden) {
		m_secondary_owner = owner;
		m_secondary_transform = transform;
		m_secondary_hidden = hidden;
	}

	[[nodiscard]]
	auto secondaryOwner() const noexcept -> const toast::INodeOwner* {
		return m_secondary_owner;
	}

	[[nodiscard]]
	auto renderingFrame() const -> const RenderFrame* {
		return m_rendering_frame;
	}

	[[nodiscard]]
	auto getRenderDocAPI() const noexcept -> const RENDERDOC_API_1_6_0* {
		return m_core->getRenderDocAPI();
	}

	[[nodiscard]]
	auto getOutputTarget() const noexcept -> const IOutputTarget& {
		return *m_output_target;
	}

	static VulkanRenderer* instance;

private:
	/// False when nothing was rendered
	auto drawFrame(RenderFrame& frame_data) -> bool;
	void waitForOutputImage();

	void mainRenderThread();

	/// Everything one frame's vkQueueSubmit2 and vkQueuePresentKHR need, owned so the render thread can move on
	struct PendingSubmit {
		vk::CommandBuffer command_buffer;
		std::array<sync::SemaphoreWait, 3> waits {};
		uint32_t wait_count = 0;
		std::array<sync::SemaphoreSignal, 2> signals {};
		uint32_t signal_count = 0;
		vk::Fence fence;
		std::optional<vk::FrameBoundaryEXT> frame_boundary;
		/// Chained after the frame boundary, only on the synchronous path since it points at output target state
		const void* chain = nullptr;
		uint32_t image_index = 0;
		vk::Semaphore present_wait;
	};

	/// Submits, flushes deferred async compute and presents, returning the present result
	auto executeSubmit(const PendingSubmit& submit) -> vk::Result;
	void submitThreadMain();

	std::atomic_bool m_running {false};

	std::thread m_render_thread;
	/// Held by the render thread while it records a frame, see pauseRecording
	std::mutex m_record_mutex;

	/// Submit and present run here so recording the next frame overlaps the driver time
	std::thread m_submit_thread;
	std::mutex m_submit_mutex;
	std::condition_variable m_submit_cv;
	std::condition_variable m_submit_idle_cv;
	std::deque<PendingSubmit> m_submit_queue;
	bool m_submit_busy = false;
	bool m_submit_stop = false;
	uint64_t m_submits_queued = 0;
	/// Acquire (render thread) and present (submit thread) both need external sync on the swapchain
	std::mutex m_swapchain_mutex;
	std::atomic<uint64_t> m_submits_done {0};

	std::array<RenderFrame, k_render_frames> m_render_frames;
	/// Main thread only
	uint32_t m_write_index = 0;

	TOAST_LOCKABLE(std::mutex, m_queue_mutex, "Render frame queue");

	toast::ConditionVariable m_frame_cv;

	std::queue<uint32_t> m_ready_frames;
	const RenderFrame* m_rendering_frame = nullptr;

	std::counting_semaphore<k_render_frames> m_free_frames {k_render_frames};

	void acquireFrameSlot() noexcept;

	/// Tick thread only
	enum class FrameSlot : uint8_t {
		none,
		held,
		missed
	};
	FrameSlot m_frame_slot = FrameSlot::none;
	std::chrono::steady_clock::time_point m_tick_deadline;

	struct DepthResources {
		std::optional<vma::raii::Image> image;
		std::optional<vk::raii::ImageView> view;
		sync::ImageState state;
	};

	struct SceneColorResources {
		std::optional<vma::raii::Image> image;
		std::optional<vk::raii::ImageView> view;
		sync::ImageState state;
	};

	void createGraphicsCommandPool();
	void createTransferCommandPool();
	void createFrameContexts();

	void createPerImageSync();
	void createDepthResources();
	void createSceneColorResources();

	/// @returns true when this frame had voxels to draw
	auto recordVoxelScopes(FrameContext& frame, const vk::Viewport& viewport, const vk::Rect2D& scissor, bool depth_loaded) -> bool;

	void publishCompletedFrames();

	void updateVoxelTraceScene(uint32_t frame_index);
	/// The trace job's second half: decides m_trace_bricks and prepares the brick BLAS builds it records
	void prepareVoxelBlas(uint32_t frame_index);
	/// The trace job's last step: decides m_voxel_queries and builds the voxel TLAS instances the AS builds add
	void prepareVoxelQueries(uint32_t frame_index);
	void recordAccelerationStructureBuilds(FrameContext& frame);

	void createPresentResources();
	void recordDepthUpscale(vk::CommandBuffer cmd, const vk::Rect2D& area);
	void createDescriptorPool();
	void createDefaultTexture();

	void createFailsafeTextures();
	void createDefaultShadowMap();
	void createDefaultCubemap();
	void createDefaultDetailArray();
	void ensureMaterialPasses(RenderFrame& frame_data);
	/// After the pass updates so the prepass never writes depth the color pass leaves empty
	void hideInstancesWithoutPipeline(RenderFrame& frame_data);

	void recordFrame(FrameContext& frame, uint32_t image_index) noexcept;

	/// @note Expects an open rendering scope with m_pass_mutex held
	/// Opaque meshes then the sky then blended meshes and voxel glass far to near
	/// @p capture_backdrop ends the world scope copies the scene behind glass and resumes it
	void recordMeshScene(
	    vk::CommandBuffer cmd, uint32_t image_index, bool voxel_glass, const std::function<void()>& capture_backdrop
	);

	struct PunctualShadowCandidate {
		size_t light_index = 0;
		float distance_squared = 0.0f;
		float resolution_scale = 1.0f;
		/// The light shadow distance where 0 is no limit
		float shadow_distance = 0.0f;
		bool visible = true;
		uint64_t key = 0;
		float importance = 0.0f;
	};

	void fitShadowViews(
	    RenderFrame& frame, float aspect, int32_t shadow_caster_index, const glm::vec3& shadow_caster_direction,
	    const std::vector<PunctualShadowCandidate>& spot_candidates, const std::vector<PunctualShadowCandidate>& point_candidates
	);

	/// Fills m_tick_slot_of with the slot of each candidate or -1
	void assignShadowSlots(const std::vector<PunctualShadowCandidate>& candidates, std::span<shadow_slots::Slot> slots);

	void releaseShadowSlots();

	/// Drops unseen lights without a shadow slot then ranks and caps what is left
	void finalizeLights(RenderFrame& frame);

	struct LightGather {
		glm::vec3 ambient_sum {0.0f};
		uint32_t directional_count = 0;
		int32_t shadow_caster_index = -1;
		glm::vec3 shadow_caster_direction {0.0f};
	};

	void resetFrameBuild(RenderFrame& frame);
	void gatherMeshProxies(RenderFrame& frame);
	void gatherReflectionProbes(RenderFrame& frame, vk::Extent2D render_extent);
	/// Fills frame lights and the shadow candidate lists
	auto gatherLights(RenderFrame& frame) -> LightGather;
	void writeProbeUniforms(RenderFrame& frame);
	void logLightingInputs(const RenderFrame& frame, glm::vec3 ambient_sum, uint32_t directional_count);
	void copyGizmoState(RenderFrame& frame);
	/// Culls sorts and packs instance data so it runs after every proxy is gathered
	void cullAndBuildInstances(RenderFrame& frame);
	void updateTemporalAA(RenderFrame& frame, vk::Extent2D render_extent);

	struct UploadSlot {
		vk::raii::CommandBuffer command_buffer = nullptr;
		/// m_upload_timeline reaches it once the batch completed
		uint64_t timeline_value = 0;
		bool in_flight = false;
	};

	static constexpr uint32_t k_upload_slots = 4;

	struct BatchedUploadGroup {
		std::vector<std::unique_ptr<PendingResourceUpload>> jobs;
		uint32_t slot = 0;
	};

	vk::raii::CommandPool m_command_pool = nullptr;
	vk::raii::CommandPool m_transfer_command_pool = nullptr;
	vk::raii::DescriptorPool m_descriptor_pool = nullptr;

	std::vector<UploadSlot> m_upload_slots;
	uint32_t m_next_upload_slot = 0;

	vk::raii::Semaphore m_upload_timeline = nullptr;
	uint64_t m_upload_timeline_value = 0;
	/// Newest value whose acquires are recorded and newest a graphics submit waited on
	uint64_t m_upload_acquired_value = 0;
	uint64_t m_upload_waited_value = 0;

	static constexpr vk::DeviceSize k_upload_host_budget = 256ull << 20;

	/// Guarded by m_upload_mutex
	std::deque<std::unique_ptr<PendingResourceUpload>> m_upload_waiting;
	std::atomic<vk::DeviceSize> m_upload_host_bytes {0};

	std::vector<std::unique_ptr<PendingResourceUpload>> m_upload_staging;
	std::queue<BatchedUploadGroup> m_pending_uploads;
	void createUploadRing();
	void pumpUploadQueue();
	void processPendingUploads();
	void flushResourceUploads();

	/// Main thread only
	void buildVoxelProxies(RenderFrame& frame);
	TOAST_LOCKABLE(std::mutex, m_upload_mutex, "Render uploads");

	std::atomic<int> m_pending_upload_builds {0};

	const VulkanCore* m_core = nullptr;

	std::unique_ptr<IOutputTarget> m_output_target;
	std::vector<std::unique_ptr<IRenderPass>> m_render_passes;
	std::vector<std::shared_ptr<IRenderPass>> m_retiring_passes;
	std::vector<std::unique_ptr<IComputePass>> m_compute_passes;
	std::vector<std::unique_ptr<IPostProcessPass>> m_post_process_passes;

	std::unordered_map<assets::Material*, std::unique_ptr<MaterialPass>> m_material_passes;
	/// Guards m_material_passes and m_render_passes
	mutable TOAST_LOCKABLE(std::mutex, m_pass_mutex, "Render passes");
	std::atomic_bool m_pending_material_pass_clear {false};
	event::Listener m_asset_listener;

	assets::Handle<assets::Material> m_default_material;
	bool m_default_material_warned = false;

	VulkanTexture m_default_texture;
	VulkanTexture m_fail_load_texture;
	VulkanTexture m_fail_gpu_texture;
	VulkanTexture m_missing_texture;
	vk::raii::Sampler m_failsafe_sampler = nullptr;
	VulkanTexture m_default_black_texture;
	VulkanTexture m_default_normal_texture;
	vk::raii::Sampler m_default_sampler = nullptr;

	std::optional<vma::raii::Image> m_default_shadow_image;
	vk::raii::ImageView m_default_shadow_view = nullptr;
	vk::raii::Sampler m_default_shadow_sampler = nullptr;

	std::optional<vma::raii::Image> m_default_cube_image;
	vk::raii::ImageView m_default_cube_view = nullptr;

	const ClusterLightingPass* m_cluster_lighting_pass = nullptr;

	const ShadowPass* m_shadow_pass = nullptr;

	EnvironmentPass* m_environment_pass = nullptr;
	std::mutex m_environment_mutex;
	std::string m_global_environment_uri;
	/// Last map the tick asked the pass for, so a map that fails to load is not retried every frame
	std::string m_requested_environment_uri;
	uint64_t m_ambient_environment_uid = 0;
	std::string m_ambient_environment_uri;

	ReflectionProbePass* m_reflection_probe_pass = nullptr;

	VoxelPass* m_voxel_pass = nullptr;

	DebrisPass* m_debris_pass = nullptr;
	GiClipmapPass* m_gi_clipmap_pass = nullptr;
	bool m_glass_backdrop_captured = false;
	bool m_glass_nearest_valid = false;

	mutable std::mutex m_detail_mutex;
	assets::Handle<assets::DetailTexture> m_voxel_detail_project;
	assets::Handle<assets::DetailTexture> m_voxel_detail_preview;
	std::unique_ptr<VulkanTexture> m_detail_array;
	std::unique_ptr<VulkanTexture> m_detail_array_pending;
	std::vector<std::unique_ptr<VulkanTexture>> m_detail_array_retired;
	uint64_t m_detail_built_uid = 0;
	uint32_t m_detail_built_revision = 0;
	std::optional<vma::raii::Image> m_default_detail_image;
	vk::raii::ImageView m_default_detail_view = nullptr;
	vk::raii::Sampler m_detail_sampler = nullptr;
	GiSettings m_gi_settings;
	TracedSpecularPass* m_traced_specular_pass = nullptr;
	TaaPass* m_taa_pass = nullptr;
	bool m_traced_specular_frame = false;
	bool m_ssr_frame = false;
	/// DebrisPass::prepare result, run before the shadow pass so both draw the same step
	bool m_debris_prepared = false;

	std::atomic_bool m_probe_bake_requested {false};
	std::atomic<uint32_t> m_probe_stale_count {0};
	/// probe = cursor / 6 and face = cursor % 6 or -1 when idle
	int32_t m_probe_bake_cursor = -1;
	bool m_probe_auto_baked = false;
	vk::Format m_depth_format = vk::Format::eUndefined;
	DepthResources m_depth_resources;
	/// Only below render scale 1
	DepthResources m_output_depth;
	DepthResources m_glass_backdrop_depth;
	DepthResources m_glass_nearest_depth;

	static constexpr vk::Format m_scene_color_format = vk::Format::eR16G16B16A16Sfloat;
	SceneColorResources m_scene_color;
	SceneColorResources m_glass_backdrop;
	SceneColorResources m_glass_mask;
	SceneColorResources m_glass_nearest_normal;
	SceneColorResources m_glass_nearest_motion;
	SceneColorResources m_glass_backdrop_normal;

	static constexpr vk::Format m_scene_normal_format = renderer::k_scene_normal_format;
	SceneColorResources m_scene_normal;

	static constexpr vk::Format m_scene_indirect_format = renderer::k_scene_indirect_format;
	SceneColorResources m_scene_indirect;

	SceneColorResources m_scene_ambient_specular;

	static constexpr vk::Format m_scene_motion_format = renderer::k_scene_motion_format;
	SceneColorResources m_scene_motion;

	SceneColorResources m_voxel_albedo;
	SceneColorResources m_voxel_material;
	SceneColorResources m_voxel_face_normal;
	SceneColorResources m_voxel_detail_normal;
	SceneColorResources m_voxel_noisy_diffuse;
	SceneColorResources m_voxel_denoised_indirect;
	bool m_voxel_denoised_indirect_frame = false;
	/// Half the render extent
	SceneColorResources m_voxel_gi;
	SceneColorResources m_voxel_ao;
	SceneColorResources m_voxel_noisy_specular;
	/// The voxel lighting writes the parity one and reads the other
	std::array<SceneColorResources, 2> m_voxel_reservoirs;
	/// The lighting scope reservoirs when the spatial pass then writes m_voxel_reservoirs
	SceneColorResources m_voxel_candidate_reservoirs;
	uint32_t m_voxel_reservoir_parity = 0;
	bool m_voxel_reservoir_written = false;
	bool m_voxel_reservoir_history = false;
	uint64_t m_voxel_reservoir_sequence = 0;

	std::atomic<uint32_t> m_voxel_light_candidates {8};
	std::atomic<uint32_t> m_voxel_shadow_instances {256};
	std::atomic_bool m_voxel_trace_bricks {true};
	std::atomic<uint32_t> m_voxel_blas_budget {262144};
	std::atomic<float> m_voxel_trace_cell_size {4.0f};
	std::atomic<uint32_t> m_voxel_sun_reach {200};
	std::atomic<bool> m_voxel_ambient_rays {true};
	std::atomic<bool> m_voxel_ambient_ray_query {true};
	std::atomic<float> m_voxel_ambient_reach {2.4f};
	std::atomic_bool m_voxel_traced_specular {true};
	std::atomic_bool m_volumetrics {true};
	std::atomic<uint32_t> m_volumetric_steps {24};
	std::atomic<uint32_t> m_volumetric_quality {2};
	std::atomic<uint32_t> m_volumetric_lights {8};
	std::atomic_bool m_volumetric_light_shadows {true};
	std::atomic_bool m_volumetric_quarter {false};
	std::atomic<float> m_volumetric_distance {100.0f};
	std::atomic<float> m_voxel_specular_roughness {0.6f};
	std::atomic<float> m_voxel_specular_reach {32.0f};
	std::atomic_bool m_voxel_specular_hit_lights {true};
	std::atomic<uint32_t> m_voxel_glass_lit_surfaces {4};
	std::atomic<float> m_voxel_glass_reflection_reach {32.0f};
	std::atomic<float> m_glass_glow_scale {1.0f};
	std::atomic<float> m_voxel_glass_coarse_distance {30.0f};
	std::atomic_bool m_glass_cost_view {false};
	std::atomic_bool m_voxel_glass_shadows {true};
	std::atomic<float> m_display_sdr_white {2.5375f};
	std::atomic<float> m_display_hdr_headroom {1.0f};
	std::atomic<float> m_hdr_paper_white_nits {0.0f};
	std::atomic<float> m_hdr_peak_nits {0.0f};
	event::Listener m_hdr_listener;
	std::atomic_bool m_voxel_shadow_maps_only {false};
	std::atomic<float> m_motion_blur_strength {0.5f};
	std::atomic<float> m_motion_blur_max_length {0.04f};
	std::atomic<uint32_t> m_motion_blur_samples {12};
	std::atomic<float> m_ssr_reach {0.0f};
	std::atomic<uint32_t> m_ssr_steps {0};
	std::atomic<uint32_t> m_voxel_glass_shadow_reach {50};
	std::atomic_bool m_voxel_cell_boxes {true};
	std::atomic_bool m_voxel_occlusion {true};
	std::atomic_bool m_voxel_mesh_shaders {true};
	std::atomic<float> m_voxel_occlusion_min_hidden {0.05f};
	std::atomic<uint32_t> m_voxel_occlusion_idle_frames {120};
	std::atomic<float> m_voxel_raster_pixels {4.0f};

	ShaderLayout m_present_layout;
	VulkanPipeline m_present_pipeline;
	vk::raii::Sampler m_present_sampler = nullptr;
	std::vector<vk::raii::DescriptorSet> m_present_sets;
	DescriptorCache<vk::ImageView> m_present_bound;
	VulkanPipeline m_depth_upscale_pipeline;
	vk::raii::Sampler m_depth_upscale_sampler = nullptr;
	std::vector<vk::raii::DescriptorSet> m_depth_upscale_sets;
	DescriptorCache<vk::ImageView> m_depth_upscale_bound;

	TracyVkCtx m_tracy_vk_ctx = nullptr;
	std::unique_ptr<GpuTimer> m_gpu_timer;

	std::vector<FrameContext> m_frames;
	std::vector<vk::raii::Semaphore> m_render_finished_per_image;
	std::vector<vk::Fence> m_images_in_flight;
	std::vector<sync::Usage> m_output_image_usage;

	/// Acquire halves of finished uploads flushed at the start of the next frame
	sync::BarrierBatch m_pending_acquires;
	uint32_t m_current_frame = 0;

	toast::Camera* m_camera = nullptr;
	toast::Camera* m_requested_camera = nullptr;
	toast::Camera* m_camera_override = nullptr;

	GizmoState m_gizmo_state;

	/// Sorted
	std::vector<uint64_t> m_outlined_rids;

	[[nodiscard]]
	auto isOutlined(uint64_t node_rid) const -> bool {
		return std::ranges::binary_search(m_outlined_rids, node_rid);
	}

	[[nodiscard]]
	auto blendPostProcessVolumes(const glm::vec3& camera_position) -> PostProcessSettings;

	void gatherFogVolumes(RenderFrame& frame, const glm::vec3& camera_position);

	PostProcessParams m_base_params;
	std::mutex m_base_params_mutex;
	/// Scratch for the per-frame blend, tick thread only
	PostProcessParams m_blend_params;
	void repairBaseParamsLocked();
	void copyBaseParams(PostProcessParams& out);

	std::atomic_bool m_traced_shadows_enabled {false};
	/// Logs once each time the fallback starts
	bool m_traced_shadows_voxel_fallback_logged = false;

	std::atomic_bool m_taa_enabled {true};
	std::atomic_bool m_dlss_requested {true};
	std::atomic_bool m_dlss_active {false};
	std::atomic<float> m_render_scale {1.0f};
	std::mutex m_setting_request_mutex;
	std::vector<std::pair<std::string, toast::params::Value>> m_setting_requests;
	/// Of the current targets
	std::atomic<float> m_applied_render_scale {1.0f};
	std::atomic<float> m_taa_history_weight {0.9f};

	/// Game thread only
	struct TaaHistory {
		glm::mat4 previous_view_projection {1.0f};
		const toast::Camera* camera = nullptr;
		uint64_t jitter_index = 0;
		bool has_previous = false;
		bool was_active = false;
	};

	TaaHistory m_taa_history;

	std::atomic_bool m_debug_draw_enabled {false};
	std::atomic_bool m_pipelines_settled {false};
	std::mutex m_debug_line_mutex;    // what in the actual fuck is this vro
	std::vector<debug::Vertex> m_pending_debug_line_vertices;
	bool m_collecting_debug_lines = false;

	void beginDebugLineCollection(RenderFrame& frame);
	void endDebugLineCollection();

	const toast::INodeOwner* m_render_owner_filter = nullptr;

	const toast::INodeOwner* m_secondary_owner = nullptr;
	glm::mat4 m_secondary_transform {1.0f};
	const toast::Node* m_secondary_hidden = nullptr;

	[[nodiscard]]
	auto ownerTransform(const toast::Node& node) const -> const glm::mat4*;

	event::Listener m_capture_listener;
	std::atomic_bool m_capture_frame_requested {false};

#if defined(TOAST_DEV_TOOLS)
	event::Listener m_imgui_input_listener;
	glm::vec2 m_imgui_mouse_pos {-1.0f, -1.0f};
	bool m_imgui_game_mouse_locked = false;
	std::array<bool, 3> m_imgui_mouse_down {};
	float m_imgui_wheel_x_accum = 0.0f;
	float m_imgui_wheel_y_accum = 0.0f;
	std::vector<ImGuiKeyEvent> m_imgui_key_events_accum;
	std::vector<uint32_t> m_imgui_char_events_accum;
#endif

	event::Listener m_render_mode_listener;
	uint32_t m_render_mode = 0;

	UIFrameBuilder m_ui_frame_builder;

	TOAST_LOCKABLE(std::mutex, m_mesh_proxy_mutex, "Render mesh proxies");
	std::vector<toast::MeshNode*> m_mesh_proxy_nodes;
	std::vector<std::pair<toast::Node3D*, void (*)(toast::Node3D&)>> m_debug_nodes;

	std::mutex m_voxel_proxy_mutex;
	std::vector<toast::VoxelNode*> m_voxel_proxy_nodes;
	std::vector<toast::VoxelNode*> m_tick_voxel_nodes;

	std::shared_ptr<VoxelGpuStorage> m_voxel_storage;
	std::shared_ptr<VoxelGpuStorage> m_voxel_storage_pending;

	mutable std::mutex m_voxel_collision_mutex;
	std::shared_ptr<const VoxelCollisionWorld> m_voxel_collision_world;

	struct VoxelSceneKey {
		uint64_t node_rid = 0;
		uint32_t revision = 0;
		uint32_t content = 0;
		const voxel::Palette* palette = nullptr;

		uint32_t palette_revision = 0;

		[[nodiscard]]
		auto operator==(const VoxelSceneKey&) const -> bool = default;
	};

	std::vector<VoxelSceneKey> m_voxel_scene_key;

	/// One volume buildVoxelProxies found this tick
	struct VoxelGathered {
		uint64_t id;
		const voxel::Volume* volume;
		const voxel::Palette* palette;
		glm::mat4 model;
#if defined(TOAST_DEV_TOOLS)
		/// Node name and the suffix are only joined when a pack needs the debug rows
		std::string_view debug_name;
		std::string_view debug_suffix;
		uint32_t fragment_slot = ~0u;
#endif
		bool data_only = false;
		const toast::VoxelNode* node = nullptr;
		uint64_t outline_id = 0;
		bool piece_outlined = false;
		bool outline_only = false;
		glm::vec4 highlight {0.0f};
	};

	/// Tick thread scratch that keeps its capacity, thousands of debris fragments made these regrow every tick
	std::vector<VoxelGathered> m_voxel_gathered;
	std::vector<VoxelSceneKey> m_voxel_gathered_key;

	VoxelChangeTracker m_voxel_change_tracker;

	/// Describes the newest storage whether published or pending so a patch starts from it
	VoxelScenePatcher m_voxel_patcher;

	/// Advanced once per committed frame (not a probe capture), the voxel proxy math compares it to promote the model
	/// drawn last into the previous one for motion vectors
	uint64_t m_voxel_motion_epoch = 1;

	/// Per volume math reused while its model and dims hold
	struct VoxelProxyMath {
		glm::mat4 model {1.0f};
		glm::mat4 inverse {1.0f};
		glm::vec4 sphere {0.0f};
		glm::uvec3 dims {0};
		uint32_t record = 0;
		bool mirrored = false;
		uint64_t frame = 0;
		VoxelCollisionWorld::Volume collision;
		/// Storage the record and dims were looked up in, 0 forces a lookup
		uint64_t storage_generation = 0;
		/// Motion vectors: drawn this frame, and the one drawn in the last committed frame
		glm::mat4 drawn_model {1.0f};
		glm::mat4 previous_model {1.0f};
		uint64_t drawn_epoch = 0;
		bool has_previous = false;
	};

	std::unordered_map<uint64_t, VoxelProxyMath> m_voxel_proxy_math;
	/// Scratch for the camera distance order of the voxel proxies
	std::vector<uint32_t> m_voxel_sort_order;
	std::vector<VoxelVolumeProxy> m_voxel_sorted;
	uint64_t m_voxel_proxy_frame = 0;

	/// What the published collision world was built from so a still scene keeps it
	const VoxelGpuStorage* m_voxel_collision_storage = nullptr;
	size_t m_voxel_collision_count = 0;
	/// Collision entries of this frame's drawn proxies, scratch that keeps its capacity
	std::vector<VoxelCollisionWorld::Volume> m_voxel_collision_volumes;
	std::unordered_map<uint64_t, glm::mat4> m_mesh_previous_models;
	bool m_voxel_upload_failed_warned = false;

	/// Toggling re-packs to add or drop the mirror
	bool m_voxel_mirror_kept = false;
#if defined(TOAST_DEV_TOOLS)
	uint64_t m_voxel_upload_sequence = 0;
#endif

	std::mutex m_light_proxy_mutex;
	std::vector<toast::Light*> m_light_proxy_nodes;

	std::mutex m_camera_proxy_mutex;
	std::vector<toast::Camera*> m_camera_proxy_nodes;

	std::mutex m_reflection_probe_mutex;
	std::vector<toast::ReflectionProbe*> m_reflection_probe_nodes;

	/// Guarded by m_reflection_probe_mutex
	std::vector<toast::IrradianceVolume*> m_irradiance_volume_nodes;

	/// Guarded by m_reflection_probe_mutex
	std::vector<toast::PostProcessVolume*> m_post_process_volume_nodes;

	/// Guarded by m_reflection_probe_mutex
	std::vector<toast::FogVolume*> m_fog_volume_nodes;
	std::vector<toast::FogVolume*> m_tick_fog_volumes;

	std::vector<toast::MeshNode*> m_tick_mesh_nodes;
	std::vector<toast::Light*> m_tick_light_nodes;
	std::vector<toast::Camera*> m_tick_camera_nodes;
	std::vector<toast::ReflectionProbe*> m_tick_probe_nodes;
	std::vector<std::pair<uint32_t, const toast::ReflectionProbe*>> m_tick_probes_by_distance;
	std::vector<PunctualShadowCandidate> m_tick_spot_candidates;
	std::vector<PunctualShadowCandidate> m_tick_point_candidates;

	/// Survive across ticks so a shadowed light keeps its layer and its cached map
	/// Sized to shadows::spotShadowSlots() and pointShadowSlots()
	std::vector<shadow_slots::Slot> m_spot_slots;
	std::vector<shadow_slots::Slot> m_point_slots;
	uint64_t m_shadow_displaced_total = 0;

	/// Padded sphere a cascade keeps until the camera slice leaves it
	struct CascadeAnchor {
		glm::vec3 center {0.0f};
		float radius = 0.0f;
		glm::vec3 light_direction {0.0f};
		uint32_t resolution = 0;
		/// Padding the anchor had over its slice when it was fit
		float slack = 0.0f;
	};

	std::array<CascadeAnchor, shadows::k_cascade_count> m_cascade_anchors {};
	std::vector<shadow_slots::Candidate> m_tick_slot_candidates;
	std::vector<int32_t> m_tick_slot_of;

	/// Parallel to RenderFrame::lights until finalizeLights
	struct LightMeta {
		float importance = 0.0f;
		float depth_reach = 0.0f;
		bool visible = false;
	};

	std::vector<LightMeta> m_tick_light_meta;
	std::vector<uint32_t> m_tick_light_order;
	std::vector<GpuLight> m_tick_light_scratch;
	std::vector<toast::PostProcessVolume*> m_tick_post_volumes;

	std::vector<toast::IrradianceVolume*> m_irradiance_published_nodes;

	uint32_t m_irradiance_probe_total = 0;

	std::unordered_set<toast::IrradianceVolume*> m_irradiance_load_attempted;

	std::unordered_map<toast::IrradianceVolume*, ShGridKey> m_irradiance_baked_keys;

	std::atomic<uint32_t> m_irradiance_stale_count {0};

	std::atomic<uint32_t> m_visible_instance_count {0};

	uint64_t m_frame_boundary_counter = 0;

	uint64_t m_frame_sequence_counter = 0;

	std::deque<uint32_t> m_pending_publish;

	std::unique_ptr<DepthPrepass> m_depth_prepass;

	std::unique_ptr<SelectionOutline> m_selection_outline;

	std::unique_ptr<SkinningPass> m_skinning_pass;

	std::unique_ptr<RayTracingScene> m_ray_tracing_scene;

	std::unique_ptr<VoxelTraceScene> m_voxel_trace_scene;
	std::unique_ptr<VoxelBlasCache> m_voxel_blas_cache;
	/// Render thread scratch
	std::vector<VoxelTraceScene::Volume> m_trace_volumes;
	std::vector<uint64_t> m_trace_keys;
	std::vector<uint32_t> m_trace_records;
	/// Set by the trace job, read by the AS builds so both agree on whether brick BLASes are traced this frame
	bool m_trace_bricks = false;
	/// Set by the trace job: voxel ray query instances are ready to add to the TLAS this frame
	bool m_voxel_queries = false;
	/// updateVoxelTraceScene runs here from the pass updates to the AS builds; declared after what it writes so it joins first
	PrepareJob m_trace_job;

	std::unique_ptr<SkinnedBlasPool> m_skinned_blas_pool;

	/// Render thread only
	uint64_t m_last_drawn_sequence = 0;

#if defined(TOAST_DEV_TOOLS)
	/// Stats grouped by writer thread on separate cache lines to avoid false sharing
	/// Main thread writes
	alignas(64) std::atomic<uint32_t> m_skipped_builds {0};
	std::atomic<uint64_t> m_perf_ticks {0};
	std::atomic<uint64_t> m_perf_frames_built {0};
	std::atomic<uint64_t> m_perf_slot_wait_ns {0};
	std::atomic<uint64_t> m_perf_build_ns {0};

	/// Render thread writes
	alignas(64) std::atomic<uint32_t> m_out_of_order_frames {0};
	std::atomic<uint32_t> m_dropped_frames {0};
	std::atomic<float> m_frame_time_avg_ms {0.0f};
	std::atomic<float> m_frame_time_min_ms {0.0f};
	std::atomic<float> m_frame_time_max_ms {0.0f};
	std::atomic<uint64_t> m_perf_draws {0};
	std::atomic<uint64_t> m_perf_repeated_draws {0};
	std::atomic<uint64_t> m_perf_draw_work_ns {0};
	std::atomic<uint64_t> m_perf_upload_ns {0};
	std::atomic<uint64_t> m_perf_gpu_wait_ns {0};
	std::atomic<uint64_t> m_perf_acquire_ns {0};
	std::atomic<uint64_t> m_perf_record_ns {0};
	std::atomic<uint64_t> m_perf_submit_ns {0};
	std::atomic<uint64_t> m_perf_present_ns {0};
	std::atomic<uint64_t> m_perf_frame_wait_ns {0};
	std::atomic<uint64_t> m_perf_pacing_ns {0};
#endif

	alignas(64) std::atomic_bool m_cull_debug_draw {false};

	std::atomic_bool m_cull_freeze {false};
	glm::mat4 m_frozen_cull_view_projection {1.0f};
	bool m_has_frozen_cull = false;

	int32_t m_irradiance_bake_cursor = -1;
	std::atomic_bool m_irradiance_bake_requested {false};

	std::atomic_bool m_bake_active {false};
	std::unordered_set<toast::ReflectionProbe*> m_probe_load_attempted;

	std::vector<FrameUBO> m_frame_ubos;
	std::vector<FrameResources> m_frame_ubo_res;
	std::vector<FrameResources> m_joint_matrix_res;
	std::vector<FrameResources> m_fog_volume_res;

	std::optional<vma::raii::Buffer> m_blue_noise_buffer;
	std::vector<FrameResources> m_instance_res;
	std::vector<FrameResources> m_shadow_instance_res;
	bool m_joint_matrix_pool_exhausted_warned = false;

	void createFrameResources();
	void updateFrameResources(uint32_t frame_index, RenderFrame& frame_data);

	void applyResizeInternal(vk::Extent2D extent);

	static constexpr uint64_t k_no_pending_resize = 0;
	std::atomic<uint64_t> m_pending_resize_packed {k_no_pending_resize};

	std::atomic<double> m_frame_rate_limit_hz {0.0};
	std::atomic_bool m_application_focused {true};
	std::atomic_bool m_debug_windows_visible {true};
	std::atomic_bool m_debug_overlay_in_game {false};
	std::atomic_bool m_game_view {false};
	std::atomic_bool m_debug_overlay_owns_cursor {false};
	std::atomic_bool m_rendering_paused {false};
	std::atomic_bool m_clamp_to_simulation {true};
	std::atomic_bool m_low_latency {true};
};

inline void start() {
	VulkanRenderer::instance->start();
}

inline void stop() {
	VulkanRenderer::instance->stop();
}

inline auto beginFrameBuild() -> RenderFrame& {
	return VulkanRenderer::instance->getCurrentFrameBuild();
}

inline void submitFrame() {
	VulkanRenderer::instance->submitFrame();
}

inline auto getActiveCamera() -> toast::Camera* {
	return VulkanRenderer::instance->getActiveCamera();
}

inline void setActiveCamera(toast::Camera& camera) {
	VulkanRenderer::instance->setActiveCamera(&camera);
}

inline void setActiveCamera(toast::Camera* camera) {
	if (VulkanRenderer::instance != nullptr) {
		VulkanRenderer::instance->setActiveCamera(camera);
	}
}

inline void setCameraOverride(toast::Camera* camera) {
	if (VulkanRenderer::instance != nullptr) {
		VulkanRenderer::instance->setCameraOverride(camera);
	}
}

inline void forgetCamera(const toast::Camera* camera) {
	if (VulkanRenderer::instance != nullptr) {
		VulkanRenderer::instance->forgetCamera(camera);
	}
}

inline void registerMeshNodeProxy(toast::MeshNode* node) {
	VulkanRenderer::instance->registerMeshNodeProxy(node);
}

inline void unregisterMeshNodeProxy(toast::MeshNode* node) {
	VulkanRenderer::instance->unregisterMeshNodeProxy(node);
}

inline auto registerVoxelNodeProxy(toast::VoxelNode* node) -> bool {
	if (VulkanRenderer::instance == nullptr) {
		return false;
	}
	VulkanRenderer::instance->registerVoxelNodeProxy(node);
	return true;
}

inline void unregisterVoxelNodeProxy(toast::VoxelNode* node) {
	if (VulkanRenderer::instance != nullptr) {
		VulkanRenderer::instance->unregisterVoxelNodeProxy(node);
	}
}

inline void registerLightNodeProxy(toast::Light* node) {
	VulkanRenderer::instance->registerLightNodeProxy(node);
}

inline void unregisterLightNodeProxy(toast::Light* node) {
	VulkanRenderer::instance->unregisterLightNodeProxy(node);
}

inline void registerCameraNodeProxy(toast::Camera* node) {
	if (VulkanRenderer::instance != nullptr) {
		VulkanRenderer::instance->registerCameraNodeProxy(node);
	}
}

inline void unregisterCameraNodeProxy(toast::Camera* node) {
	if (VulkanRenderer::instance != nullptr) {
		VulkanRenderer::instance->unregisterCameraNodeProxy(node);
	}
}

inline void registerReflectionProbeProxy(toast::ReflectionProbe* node) {
	VulkanRenderer::instance->registerReflectionProbeProxy(node);
}

inline void unregisterReflectionProbeProxy(toast::ReflectionProbe* node) {
	VulkanRenderer::instance->unregisterReflectionProbeProxy(node);
}

inline void registerIrradianceVolumeProxy(toast::IrradianceVolume* node) {
	VulkanRenderer::instance->registerIrradianceVolumeProxy(node);
}

inline void unregisterIrradianceVolumeProxy(toast::IrradianceVolume* node) {
	VulkanRenderer::instance->unregisterIrradianceVolumeProxy(node);
}

inline void registerPostProcessVolumeProxy(toast::PostProcessVolume* node) {
	VulkanRenderer::instance->registerPostProcessVolumeProxy(node);
}

inline void unregisterPostProcessVolumeProxy(toast::PostProcessVolume* node) {
	VulkanRenderer::instance->unregisterPostProcessVolumeProxy(node);
}

inline void registerFogVolumeProxy(toast::FogVolume* node) {
	VulkanRenderer::instance->registerFogVolumeProxy(node);
}

inline void unregisterFogVolumeProxy(toast::FogVolume* node) {
	VulkanRenderer::instance->unregisterFogVolumeProxy(node);
}

inline void queueResourceUpload(std::unique_ptr<PendingResourceUpload> upload) {
	VulkanRenderer::instance->queueResourceUpload(std::move(upload));
}

inline void applyResize(vk::Extent2D extent) {
	VulkanRenderer::instance->applyResize(extent);
}

inline auto getOutputTarget() -> const IOutputTarget& {
	return VulkanRenderer::instance->getOutputTarget();
}

inline auto getCore() -> const VulkanCore& {
	return VulkanRenderer::instance->getCore();
}

inline auto getRenderDocAPI() -> const RENDERDOC_API_1_6_0* {
	return VulkanRenderer::instance->getRenderDocAPI();
}

/// Not thread safe
inline auto renderingFrame() -> const RenderFrame* {
	return VulkanRenderer::instance->renderingFrame();
}

}    // namespace renderer

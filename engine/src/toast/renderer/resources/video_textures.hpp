/// @file video_textures.hpp
/// @author dario
/// @date 26 Nov 2026

#pragma once

#include <cstdint>
#include <optional>
#include <toast/export.hpp>
#include <utility>
#include <vulkan/vulkan.hpp>

namespace assets {
class Video;
}

namespace renderer {

/// Every loaded video decodes once on the thread pool and shows through one image per frame in flight
class VideoTextures {
public:
	TOAST_API static void registerVideo(const assets::Video& video);
	TOAST_API static void unregisterVideo(const assets::Video& video);

	/// The image @p frame_index samples and its generation
	static auto view(const assets::Video& video, uint32_t frame_index) -> std::optional<std::pair<vk::ImageView, uint64_t>>;

	/// True if video failed
	static auto failed(const assets::Video& video) -> bool;

	/// once per frame before anything samples a video
	static void record(vk::CommandBuffer cmd, uint32_t frame_index);

	static void shutdown();

#if defined(TOAST_DEV_TOOLS)
	struct CacheStats {
		size_t budget_bytes = 0;
		/// Reserved by cached videos up front, decoded is how much of that is filled so far
		size_t reserved_bytes = 0;
		size_t decoded_bytes = 0;
		/// Videos over the budget decode every frame into a triple buffer plus per-frame staging instead
		uint32_t streaming_videos = 0;
		size_t streaming_bytes = 0;
	};

	static auto cacheStats() -> CacheStats;
#endif
};

}

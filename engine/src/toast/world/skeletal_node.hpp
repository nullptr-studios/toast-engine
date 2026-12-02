/**
 * @file skeletal_node.hpp
 * @author dario
 * @date 9 Nov 2026
 */

#pragma once
#include "clip_playback.hpp"
#include "node_3d.hpp"

#include <span>
#include <string>
#include <toast/assets/animation.hpp>
#include <toast/assets/types.hpp>
#include <unordered_map>
#include <vector>

namespace toast {

/// Also ticked outside Play by Workspace::tickAnimationPreviews()
class [[ToastNode, Icon("Bone")]] TOAST_API SkeletalNode : public Node3D {
public:
	SkeletalNode() = default;

	/// Empty plays the first clip
	[[Reflect]]
	auto play(std::string_view clip_name) -> bool;

	/// Blends from the current pose into the clip over @p seconds
	[[Reflect]]
	auto crossfade(std::string_view clip_name, float seconds) -> bool;

	[[Reflect]]
	void stop();

	/// Plays a clip over the base one on @p bone_name and every bone below it, at normal speed
	/// Repeating the same looping layer keeps it running
	[[Reflect]]
	auto playLayer(std::string_view clip_name, std::string_view bone_name, bool loop, float fade_seconds) -> bool;

	[[Reflect]]
	void stopLayer(float fade_seconds);

	/// Rotates a bone around its own pivot in skeleton space on top of the clips, kept until set again
	[[Reflect]]
	auto setBoneRotation(std::string_view bone_name, const glm::quat& rotation) -> bool;

	[[Reflect]]
	void pause(bool value) {
		m_playback.paused = value;
	}

	[[nodiscard, Reflect]]
	auto isPlaying() const noexcept -> bool {
		return m_playback.playing;
	}

	[[nodiscard, Reflect]]
	auto isPaused() const noexcept -> bool {
		return m_playback.paused;
	}

	/// Empty when no clip was played yet
	[[nodiscard, Reflect]]
	auto clipName() const -> std::string {
		return m_playback.clip != nullptr ? m_playback.clip->name : std::string {};
	}

	[[nodiscard, Reflect]]
	auto clipTime() const noexcept -> float {
		return m_playback.time;
	}

	[[nodiscard, Reflect]]
	auto clipDuration() const noexcept -> float {
		return m_playback.clip != nullptr ? m_playback.clip->duration : 0.0f;
	}

	[[Reflect]]
	void seek(float seconds) noexcept {
		m_playback.time = seconds;
	}

	/// Fires once when a non looping clip reaches its end
	signals::Signal<std::string_view> clip_finished;

	[[nodiscard]]
	auto time() const noexcept -> float {
		return m_playback.time;
	}

	void time(float seconds) noexcept { m_playback.time = seconds; }

	[[nodiscard, Reflect]]
	auto boneIndex(std::string_view bone_name) -> int32_t;

	[[nodiscard]]
	auto boneCount() const noexcept -> int32_t {
		return static_cast<int32_t>(m_model.size());
	}

	[[nodiscard]]
	auto boneName(int32_t bone) const -> std::string_view;

	[[nodiscard]]
	auto boneModelTransform(int32_t bone) const -> const glm::mat4&;

	[[nodiscard]]
	auto boneWorldTransform(int32_t bone) -> glm::mat4;

	[[nodiscard]]
	auto boneParents() const noexcept -> std::span<const int32_t> {
		return m_parents;
	}

	[[nodiscard]]
	auto skeleton() -> const assets::Skeleton*;

	/// Skin joint index to bone index, -1 where this skeleton lacks the joint
	[[nodiscard]]
	auto skinBones(const assets::Skin& skin) -> std::span<const int32_t>;

	/// Advances playback, poses bones and moves attachments, public for editor previews
	void tick();

	void drawBones();

	[[nodiscard]]
	auto alwaysDrawsBones() const noexcept -> bool {
		return m_draw_bones;
	}

private:
	void init();
	void destroy();
	void begin();
	void updateInspectorMessages() override;
	auto inspectorOptions(std::string_view field_name) -> std::vector<std::string> override;
	void onReflectedFieldChanged(std::string_view field_name) override;

	auto bindSkeleton() -> const assets::Skeleton*;
	void bindTracks(const assets::Skeleton& skeleton);
	void computeModel(const assets::Skeleton& skeleton);
	/// @returns true while the layer changes the pose
	auto advanceLayer(float delta) -> bool;
	void composePose(const assets::Skeleton& skeleton);
	void applyNodeTracks();
	void applyAttachments(const assets::Skeleton& skeleton);
	auto resolveNode(const std::string& name) -> Node3D*;

	[[Reflect, Name("Skeleton")]]
	assets::Handle<assets::Skeleton> m_skeleton;

	/// Bone name keyed, any clip plays on any skeleton with matching names
	[[Reflect, Name("Clips")]]
	std::vector<assets::Handle<assets::Animation>> m_clips;

	/// Played on begin, empty plays nothing
	[[Reflect, Name("Autoplay"), Options]]
	std::string m_autoplay;

	[[Reflect, Name("Loop")]]
	bool m_loop = true;

	[[Reflect, Unit("x"), Range(0.0, 10.0)]]
	float m_speed = 1.0f;

	/// Off still draws while selected in the editor
	[[Reflect, Name("Draw Bones"), Group("Debug")]]
	bool m_draw_bones = false;

	struct Layer {
		ClipPlayback playback;
		/// -1 for tracks outside the layer
		std::vector<int32_t> track_to_bone;
		int32_t bone = -1;
		bool loop = false;
		float weight = 0.0f;
		float target_weight = 0.0f;
		float fade_rate = 0.0f;
	};

	ClipPlayback m_playback;
	Layer m_layer;

	/// Held so a cleared or swapped Skeleton field cannot free m_bound or reuse its address
	assets::Handle<assets::Skeleton> m_bound_asset;
	const assets::Skeleton* m_bound = nullptr;
	std::vector<assets::BonePose> m_local;
	/// m_local with the layer on top
	std::vector<assets::BonePose> m_pose;
	std::vector<assets::BonePose> m_fade_from;
	float m_fade_time = 0.0f;
	float m_fade_duration = 0.0f;
	std::vector<glm::mat4> m_model;
	std::vector<glm::quat> m_bone_rotations;
	bool m_pose_dirty = false;
	std::vector<int32_t> m_parents;

	/// Per track of m_track_clip, -1 for tracks that target nodes
	std::vector<int32_t> m_track_to_bone;
	const assets::AnimationClip* m_track_clip = nullptr;

	std::unordered_map<const assets::Skin*, std::vector<int32_t>> m_skin_bones;
	std::unordered_map<std::string, Box<Node3D>> m_node_cache;
};

}

#include "toast/renderer/render_events.hpp"

#include "toast/renderer/shaders/shader_cache.hpp"
#include "toast/renderer/vulkan_renderer.hpp"

#include <generated/render_events.pb.h>
#include <toast/events/proto_event.hpp>

namespace event {

template<>
struct ProtoTraits<RequestRenderPasses> {
	using Proto = proto::events::RequestRenderPasses;
	using Event = RequestRenderPasses;

	static auto toProto(const Event&) -> Proto { return {}; }

	static auto fromProto(const Proto&) -> Event { return {}; }
};

TOAST_PROTO_EVENT(RequestRenderPasses);

template<>
struct ProtoTraits<RenderPassList> {
	using Proto = proto::events::RenderPassList;
	using Event = RenderPassList;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		for (const auto& pass : e.passes) {
			auto* info = p.add_passes();
			info->set_name(pass.name);
			info->set_enabled(pass.enabled);
		}
		return p;
	}

	static auto fromProto(const Proto& p) -> Event {
		Event e;
		e.passes.reserve(p.passes_size());
		for (const auto& info : p.passes()) {
			e.passes.push_back(RenderPassList::PassInfo {.name = info.name(), .enabled = info.enabled()});
		}
		return e;
	}
};

TOAST_PROTO_EVENT(RenderPassList);

template<>
struct ProtoTraits<SetRenderPassEnabled> {
	using Proto = proto::events::SetRenderPassEnabled;
	using Event = SetRenderPassEnabled;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_name(e.name);
		p.set_enabled(e.enabled);
		return p;
	}

	static auto fromProto(const Proto& p) -> Event { return {p.name(), p.enabled()}; }
};

TOAST_PROTO_EVENT(SetRenderPassEnabled);

template<>
struct ProtoTraits<RequestShaderReflection> {
	using Proto = proto::events::RequestShaderReflection;
	using Event = RequestShaderReflection;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		for (const auto& uid : e.shader_uids) {
			p.add_shader_uids(uid);
		}
		return p;
	}

	static auto fromProto(const Proto& p) -> Event {
		Event e;
		e.shader_uids.assign(p.shader_uids().begin(), p.shader_uids().end());
		return e;
	}
};

TOAST_PROTO_EVENT(RequestShaderReflection);

template<>
struct ProtoTraits<ShaderReflectionReady> {
	using Proto = proto::events::ShaderReflectionReady;
	using Event = ShaderReflectionReady;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		for (const auto& uid : e.shader_uids) {
			p.add_shader_uids(uid);
		}
		p.set_success(e.success);
		p.set_error(e.error);
		return p;
	}

	static auto fromProto(const Proto& p) -> Event {
		Event e;
		e.shader_uids.assign(p.shader_uids().begin(), p.shader_uids().end());
		e.success = p.success();
		e.error = p.error();
		return e;
	}
};

TOAST_PROTO_EVENT(ShaderReflectionReady);

template<>
struct ProtoTraits<ShaderRecompiled> {
	using Proto = proto::events::ShaderRecompiled;
	using Event = ShaderRecompiled;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_uid(e.uid.get());
		return p;
	}

	static auto fromProto(const Proto& p) -> Event { return Event(toast::UID(toast::UID::fromString(p.uid()))); }
};

TOAST_PROTO_EVENT(ShaderRecompiled);

}

namespace renderer {

namespace {

void sendPassList() {
	if (VulkanRenderer::instance == nullptr) {
		return;
	}
	event::send<event::RenderPassList>(listRenderPasses());
}

}

auto listRenderPasses() -> std::vector<event::RenderPassList::PassInfo> {
	std::vector<event::RenderPassList::PassInfo> passes;
	if (VulkanRenderer::instance == nullptr) {
		return passes;
	}
	for (const auto& pass : VulkanRenderer::instance->listPasses()) {
		passes.push_back(event::RenderPassList::PassInfo {.name = pass.name, .enabled = pass.enabled});
	}
	return passes;
}

auto setRenderPassEnabled(std::string_view name, bool enabled) -> bool {
	if (VulkanRenderer::instance == nullptr) {
		return false;
	}
	VulkanRenderer::instance->setPassEnabled(name, enabled);
	sendPassList();
	return true;
}

void registerRenderEvents() {
	static bool done = false;
	if (done) {
		return;
	}
	done = true;

	static event::Listener listener;

	listener.subscribe<event::RequestRenderPasses>([] {
		sendPassList();
		return false;
	});

	listener.subscribe<event::SetRenderPassEnabled>([](const event::SetRenderPassEnabled& e) {
		setRenderPassEnabled(e.name, e.enabled);
		return false;
	});

	listener.subscribe<event::RequestShaderReflection>([](const event::RequestShaderReflection& e) {
		bool success = true;
		std::string error;

		for (const auto& uid_str : e.shader_uids) {
			const toast::UID uid(toast::UID::fromString(uid_str));
			if (uid.data() == 0 || !ShaderCache::get().ensureCompiled(uid)) {
				success = false;
				error = std::format("Shader {} failed to compile", uid_str);
				TOAST_WARN("ShaderCache", "Editor reflection request failed for {}", uid_str);
			}
		}

		event::send<event::ShaderReflectionReady>(e.shader_uids, success, error);
		return false;
	});
}

}

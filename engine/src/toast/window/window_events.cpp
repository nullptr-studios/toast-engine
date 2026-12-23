/**
 * @file window_events.cpp
 * @ingroup api_window
 */

#include "window_events.hpp"

#include "window_events.pb.h"

#include <toast/events/proto_event.hpp>

namespace event {

/// @cond PROTO_TRAITS
// One ProtoTraits specialization per window event: plain field copies, documented once in proto_event.hpp.

template<>
struct ProtoTraits<ExitApplication> {
	using Proto = proto::events::ExitApplication;
	using Event = ExitApplication;

	static auto toProto(const Event&) -> Proto { return {}; }

	static auto fromProto(const Proto&) -> Event { return {}; }
};

TOAST_PROTO_EVENT(ExitApplication);

template<>
struct ProtoTraits<WindowClose> {
	using Proto = proto::events::WindowClose;
	using Event = WindowClose;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_window_id(e.window_id);
		return p;
	}

	static auto fromProto(const Proto& p) -> Event { return Event(p.window_id()); }
};

TOAST_PROTO_EVENT(WindowClose);

template<>
struct ProtoTraits<WindowDrop> {
	using Proto = proto::events::WindowDrop;
	using Event = WindowDrop;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		auto* files = p.mutable_paths();
		files->Reserve(static_cast<int>(e.files.size()));
		files->Assign(e.files.begin(), e.files.end());
		return p;
	}

	static auto fromProto(const Proto& p) -> Event {
		return Event {
		  {p.paths().begin(), p.paths().end()}
		};
	}
};

TOAST_PROTO_EVENT(WindowDrop);

template<>
struct ProtoTraits<WindowKey> {
	using Proto = proto::events::WindowKey;
	using Event = WindowKey;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_key(e.key);
		p.set_scancode(e.scancode);
		p.set_actions(e.action);
		p.set_mods(e.mods);
		return p;
	}

	static auto fromProto(const Proto& p) -> Event { return Event {p.key(), p.scancode(), p.actions(), p.mods()}; }
};

TOAST_PROTO_EVENT(WindowKey);

template<>
struct ProtoTraits<WindowChar> {
	using Proto = proto::events::WindowChar;
	using Event = WindowChar;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_key(e.key);
		return p;
	}

	static auto fromProto(const Proto& p) -> Event { return Event {p.key()}; }
};

TOAST_PROTO_EVENT(WindowChar);

template<>
struct ProtoTraits<WindowMousePosition> {
	using Proto = proto::events::WindowMousePosition;
	using Event = WindowMousePosition;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_x(e.x);
		p.set_y(e.y);
		return p;
	}

	static auto fromProto(const Proto& p) -> Event { return Event {p.x(), p.y()}; }
};

TOAST_PROTO_EVENT(WindowMousePosition);

template<>
struct ProtoTraits<WindowMouseButton> {
	using Proto = proto::events::WindowMouseButton;
	using Event = WindowMouseButton;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_button(e.button);
		p.set_action(e.action);
		p.set_mods(e.mods);
		return p;
	}

	static auto fromProto(const Proto& p) -> Event { return Event {p.button(), p.action(), p.mods()}; }
};

TOAST_PROTO_EVENT(WindowMouseButton);

template<>
struct ProtoTraits<WindowMouseScroll> {
	using Proto = proto::events::WindowMouseScroll;
	using Event = WindowMouseScroll;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_x(e.x);
		p.set_y(e.y);
		return p;
	}

	static auto fromProto(const Proto& p) -> Event { return Event {p.x(), p.y()}; }
};

TOAST_PROTO_EVENT(WindowMouseScroll);

template<>
struct ProtoTraits<WindowResize> {
	using Proto = proto::events::WindowResize;
	using Event = WindowResize;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_width(e.width);
		p.set_height(e.height);
		return p;
	}

	static auto fromProto(const Proto& p) -> Event { return Event {p.width(), p.height()}; }
};

TOAST_PROTO_EVENT(WindowResize);

template<>
struct ProtoTraits<WindowDisplayScale> {
	using Proto = proto::events::WindowDisplayScale;
	using Event = WindowDisplayScale;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_scale(e.scale);
		return p;
	}

	static auto fromProto(const Proto& p) -> Event { return Event {p.scale()}; }
};

TOAST_PROTO_EVENT(WindowDisplayScale);

template<>
struct ProtoTraits<WindowMouseLock> {
	using Proto = proto::events::WindowMouseLock;
	using Event = WindowMouseLock;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_locked(e.locked);
		return p;
	}

	static auto fromProto(const Proto& p) -> Event { return Event {p.locked()}; }
};

TOAST_PROTO_EVENT(WindowMouseLock);

// the editor sends this when its viewport gains or loses focus, so input extensions can release held keys
template<>
struct ProtoTraits<WindowFocus> {
	using Proto = proto::events::WindowFocus;
	using Event = WindowFocus;

	static auto toProto(const Event& e) -> Proto {
		Proto p;
		p.set_focused(e.focused);
		return p;
	}

	static auto fromProto(const Proto& p) -> Event { return Event {p.focused()}; }
};

TOAST_PROTO_EVENT(WindowFocus);
/// @endcond

}

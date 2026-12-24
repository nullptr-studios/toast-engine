// Tutorial 2: an engine extension from scratch. See docs/pages/tutorials/engine-extension.md.

// [includes]
#include <atomic>
#include <cstring>
#include <toast/extensions/extension.hpp>
#include <toast/log.hpp>
#include <toast/scripting/lua.hpp>
#include <toast/time.hpp>
#include <vector>
// [includes]

namespace hitches {

// [state]
// Lua calls these from whichever thread runs the script, so they're atomics.
namespace _detail {
static std::atomic<u64> g_count {0};
static std::atomic<f64> g_worst_ms {0.0};
}

using namespace _detail;

// [state]

class HitchesExtension : public toast::Extension {
public:
	// [init]
	void init(toast::ExtensionContext& ctx) override {
		// a hot reload gives us a fresh library: pick up the count the old one left behind
		if (auto bytes = ctx.takeStash("count"); bytes && bytes->size() == sizeof(u64)) {
			u64 count = 0;
			std::memcpy(&count, bytes->data(), sizeof(count));
			g_count = count;
		}

		auto lua = ctx.lua();
		lua.function("count", [] { return g_count.load(); });
		lua.function("worst", [] { return g_worst_ms.load(); });
		lua.function("reset", [] {
			g_count = 0;
			g_worst_ms = 0.0;
		});

		TOAST_INFO(
		    "Hitches", "{} {} watching for frames over {} ms", ctx.manifest().name, ctx.manifest().versionString(), k_limit_ms
		);
	}

	// [init]

	// [tick]
	void tick(toast::ExtensionContext& /*ctx*/) override {
		// rawDelta ignores time scale, pause and the max_delta clamp: it's the real frame time
		const f64 ms = Time::rawDelta() * 1000.0;
		if (Time::frame() < k_warmup_frames || ms < k_limit_ms) {
			return;
		}
		g_count.fetch_add(1);
		if (ms > g_worst_ms.load()) {
			g_worst_ms = ms;
		}
		TOAST_WARN("Hitches", "frame {} took {:.1f} ms", Time::frame(), ms);
	}

	// [tick]

	// [unload]
	void unload(toast::ExtensionContext& ctx) override {
		const u64 count = g_count.load();
		std::vector<u8> bytes(sizeof(count));
		std::memcpy(bytes.data(), &count, sizeof(count));
		ctx.stash("count", std::move(bytes));
	}

	// [unload]

private:
	static constexpr f64 k_limit_ms = 50.0;        // three frames at 60 Hz
	static constexpr u64 k_warmup_frames = 120;    // loading frames are always slow, don't count them
};

}

// [entry]
TOAST_EXTENSION(hitches::HitchesExtension)
// [entry]

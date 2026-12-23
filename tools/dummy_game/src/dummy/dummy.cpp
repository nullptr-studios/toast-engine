/**
 * @file dummy.cpp
 * @ingroup api_tool_dummy
 */

#include "dummy.hpp"

#include <algorithm>
#include <fstream>
#include <toast/extensions/extension.hpp>
#include <toast/log.hpp>
#include <toast/scripting/lua.hpp>

namespace dummy {

void Counter::tick() {
	++ticks;
}

auto Counter::score() const -> Score {
	return {ticks, speed};
}

auto Note::load(std::vector<u8> bytes) -> std::unique_ptr<Note> {
	return std::make_unique<Note>(std::string(bytes.begin(), bytes.end()));
}

void Note::reload(std::vector<u8> bytes) {
	m_text.assign(bytes.begin(), bytes.end());
}

auto Note::create() -> std::vector<u8> {
	constexpr std::string_view k_text = "a new note\n";
	return {k_text.begin(), k_text.end()};
}

auto Note::import(assets::ImportContext& ctx, const ImportSettings& settings) -> assets::ImportResult {
	std::ifstream in(ctx.source, std::ios::binary);
	std::string text(std::istreambuf_iterator<char>(in), {});
	if (settings.uppercase) {
		std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
	}
	const auto out = ctx.dest_dir / (ctx.source.stem().string() + ".tnote");
	std::ofstream(out, std::ios::binary) << text;
	ctx.wrote(out, "note");
	return assets::ImportResult::success();
}

namespace _detail {

class DummyExtension : public toast::Extension {
	void init(toast::ExtensionContext& ctx) override {
		TOAST_INFO("Dummy", "init {}", ctx.manifest().versionString());
		ctx.lua().function("add", [](i32 a, i32 b) { return a + b; });
		ctx.lua().function("double_score", [](Score s) { return Score {s.points * 2, s.multiplier}; });
	}

	void load(toast::ExtensionContext&) override { TOAST_INFO("Dummy", "load"); }

	void tick(toast::ExtensionContext&) override { ++m_frames; }

	void unload(toast::ExtensionContext&) override { TOAST_INFO("Dummy", "unload after {} frames", m_frames); }

	void destroy(toast::ExtensionContext&) override { TOAST_INFO("Dummy", "destroy"); }

	u64 m_frames = 0;
};

}

using namespace _detail;

}

TOAST_EXTENSION(dummy::DummyExtension)

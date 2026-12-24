// Tutorial 3: a new asset type. See docs/pages/tutorials/asset-type.md.

#include "palette.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <fstream>
#include <iterator>
#include <toast/log.hpp>

namespace palettes {

namespace _detail {

// [parse_hex]
// "#ef7d57" or "ef7d57" -> color; nothing on anything else.
static auto parseHex(std::string_view text) -> std::optional<glm::vec4> {
	if (text.starts_with('#')) {
		text.remove_prefix(1);
	}
	u32 rgb = 0;
	const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), rgb, 16);
	if (text.size() != 6 || ec != std::errc {} || end != text.data() + text.size()) {
		return std::nullopt;
	}
	return glm::vec4 {
	  static_cast<f32>((rgb >> 16) & 0xFF) / 255.0F,
	  static_cast<f32>((rgb >> 8) & 0xFF) / 255.0F,
	  static_cast<f32>(rgb & 0xFF) / 255.0F,
	  1.0F,
	};
}

// [parse_hex]

static auto trim(std::string_view s) -> std::string_view {
	const auto first = s.find_first_not_of(" \t\r");
	if (first == std::string_view::npos) {
		return {};
	}
	return s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
}

static auto toHex(const glm::vec4& c) -> std::string {
	const auto byte = [](f32 v) { return static_cast<u32>(std::clamp(v, 0.0F, 1.0F) * 255.0F + 0.5F); };
	return std::format("#{:02x}{:02x}{:02x}", byte(c.r), byte(c.g), byte(c.b));
}

static auto readFile(const std::filesystem::path& path) -> std::string {
	std::ifstream in(path, std::ios::binary);
	return {std::istreambuf_iterator<char>(in), {}};
}

}

using namespace _detail;

// [parse]
auto Palette::parse(std::string_view text) -> std::vector<Swatch> {
	std::vector<Swatch> out;
	usize line_number = 0;
	while (!text.empty()) {
		const auto eol = text.find('\n');
		const auto line = trim(text.substr(0, eol));
		text = eol == std::string_view::npos ? std::string_view {} : text.substr(eol + 1);
		++line_number;
		if (line.empty() || line.starts_with(';')) {
			continue;    // blank lines and ; comments
		}
		const auto space = line.find_first_of(" \t");
		const auto color = parseHex(line.substr(0, space));
		if (!color) {
			TOAST_WARN("Palettes", "line {}: '{}' is not a #rrggbb color, skipped", line_number, line);
			continue;
		}
		out.push_back({*color, std::string(space == std::string_view::npos ? std::string_view {} : trim(line.substr(space)))});
	}
	return out;
}

// [parse]

// [load]
auto Palette::load(std::vector<u8> bytes) -> std::unique_ptr<Palette> {
	return std::make_unique<Palette>(parse({reinterpret_cast<const char*>(bytes.data()), bytes.size()}));
}

void Palette::reload(std::vector<u8> bytes) {
	m_swatches = parse({reinterpret_cast<const char*>(bytes.data()), bytes.size()});
}

// [load]

// [create]
auto Palette::create() -> std::vector<u8> {
	constexpr std::string_view k_text = "; one color per line: #rrggbb and an optional name\n#000000 black\n#ffffff white\n";
	return {k_text.begin(), k_text.end()};
}

// [create]

// [import]
auto Palette::import(assets::ImportContext& ctx, const ImportSettings& settings) -> assets::ImportResult {
	// a Lospec .hex file is the same format without names, so the parser reads it as is
	auto swatches = parse(readFile(ctx.source));
	if (swatches.empty()) {
		return assets::ImportResult::failure(std::format("{} has no colors in it", ctx.source.filename().string()));
	}
	if (settings.sort_by_lightness) {
		const auto lightness = [](const Swatch& s) { return 0.2126F * s.color.r + 0.7152F * s.color.g + 0.0722F * s.color.b; };
		std::ranges::stable_sort(swatches, {}, lightness);
	}

	std::string text = std::format("; imported from {}\n", ctx.source_uri);
	for (const auto& s : swatches) {
		text += toHex(s.color) + "\n";
	}
	const auto out = ctx.dest_dir / (ctx.source.stem().string() + ".cpal");
	std::ofstream(out, std::ios::binary) << text;
	ctx.wrote(out, "palette");
	return assets::ImportResult::success();
}

// [import]

// [thumbnail]
auto Palette::thumbnail(assets::ThumbnailContext& ctx) -> bool {
	const auto swatches = parse(readFile(ctx.source));
	if (swatches.empty()) {
		return false;    // the browser falls back to the type icon
	}
	// one vertical stripe per color, edge to edge
	ctx.rgba.resize(static_cast<usize>(ctx.size) * ctx.size * 4);
	for (u32 y = 0; y < ctx.size; ++y) {
		for (u32 x = 0; x < ctx.size; ++x) {
			const auto& c = swatches[static_cast<usize>(x) * swatches.size() / ctx.size].color;
			u8* px = &ctx.rgba[(static_cast<usize>(y) * ctx.size + x) * 4];
			px[0] = static_cast<u8>(c.r * 255.0F);
			px[1] = static_cast<u8>(c.g * 255.0F);
			px[2] = static_cast<u8>(c.b * 255.0F);
			px[3] = 255;
		}
	}
	return true;
}

// [thumbnail]

}

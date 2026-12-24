// Tutorial 3: a new asset type. See docs/pages/tutorials/asset-type.md.

#pragma once

#include <glm/vec4.hpp>
#include <memory>
#include <string>
#include <string_view>
#include <toast/assets/asset_type.hpp>
#include <vector>

namespace palettes {

// [class]
class [[ToastAsset(
    Extension(".cpal"), Sources(".hex"), Name("Palette"), Icon("palette"), Color("Magenta"), Category("Art")
)]] PALETTES_API Palette : public assets::Asset {
public:
	// [import_settings]
	// Shown in the import window when a .hex file is imported; filled by field name.
	struct [[ToastStruct]] ImportSettings {
		[[Name("Sort by lightness"), Tooltip("Darkest color first")]]
		bool sort_by_lightness = false;
	};

	// [import_settings]

	struct Swatch {
		glm::vec4 color {0.0F, 0.0F, 0.0F, 1.0F};
		std::string name;
	};

	explicit Palette(std::vector<Swatch> swatches) : m_swatches(std::move(swatches)) { }

	// Must match the type id the generator picks: snake_case of the class name.
	[[nodiscard]]
	auto type() const -> std::string_view override {
		return "palette";
	}

	[[nodiscard]]
	auto swatches() const -> const std::vector<Swatch>& {
		return m_swatches;
	}

	// [hooks]
	static auto load(std::vector<u8> bytes) -> std::unique_ptr<Palette>;
	void reload(std::vector<u8> bytes);
	static auto create() -> std::vector<u8>;
	static auto import(assets::ImportContext& ctx, const ImportSettings& settings) -> assets::ImportResult;
	static auto thumbnail(assets::ThumbnailContext& ctx) -> bool;
	// [hooks]

	// Parses the .cpal text format. Public so the importer and thumbnail can share it.
	static auto parse(std::string_view text) -> std::vector<Swatch>;

private:
	std::vector<Swatch> m_swatches;
};

// [class]

}

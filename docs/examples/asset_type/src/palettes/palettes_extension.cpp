// Tutorial 3: a new asset type. See docs/pages/tutorials/asset-type.md.

#include "palette.hpp"

#include <format>
#include <stdexcept>
#include <toast/extensions/extension.hpp>
#include <toast/scripting/lua.hpp>

namespace palettes {

namespace _detail {

namespace lua = toast::lua;

// [palette_of]
// The asset behind a Lua Asset value, or a Lua error if it's something else.
static auto paletteOf(const assets::HandleBase& handle) -> const Palette& {
	if (!handle.hasValue() || handle.get().type() != "palette") {
		throw std::runtime_error(std::format("asset '{}' is not a palette", handle.path()));
	}
	return static_cast<const Palette&>(handle.get());
}

// [palette_of]

class PalettesExtension : public toast::Extension {
public:
	// [init]
	void init(toast::ExtensionContext& ctx) override {
		// palette:count()
		lua::assetMethod("palette", "count", [](lua_State* l, const assets::HandleBase& handle) -> i32 {
			lua::Convert<i32>::push(l, static_cast<i32>(paletteOf(handle).swatches().size()));
			return 1;
		});
		// palette:color(i), 1-based like everything else in Lua; wraps around
		lua::assetMethod("palette", "color", [](lua_State* l, const assets::HandleBase& handle) -> i32 {
			const auto& swatches = paletteOf(handle).swatches();
			const auto i = lua::Convert<i32>::get(l, 2, "index");
			if (swatches.empty()) {
				throw std::runtime_error("the palette is empty");
			}
			const auto n = static_cast<i32>(swatches.size());
			lua::Convert<glm::vec4>::push(l, swatches[static_cast<usize>((((i - 1) % n) + n) % n)].color);
			return 1;
		});
		// palettes.sweetie: uri of the palette this extension ships in assets/, for toast.load()
		ctx.lua().value("sweetie", ctx.coreUri("palettes/sweetie.cpal"));
	}

	// [init]
};

}

using namespace _detail;

}

TOAST_EXTENSION(palettes::PalettesExtension)

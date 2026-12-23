/**
 * @file lua_types.hpp
 * @author Xein
 * @date 13 Jul 2026
 * @brief Small value types Lua sees: type markers (`Node3D`, `Texture`) and the two color types
 * @ingroup api_scripting
 */

#pragma once

#include <cstdint>
#include <format>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <string>
#include <toast/types.hpp>

namespace scripting {

/**
 * @brief Lua value that names a node or asset type, e.g. the global `Node3D` or `Texture`
 *
 * LuaState::registerTypeMarkers() publishes one per reflected node type and per asset type with a Lua name,
 * plus the bare `Node` and `Asset` markers that mean "any". Scripts pass them to `create`, `searchType` and
 * `getChildren`, and use them as script var defaults to declare a typed reference slot:
 * @code{.lua}
 * M.target = Node3D      -- inspector shows a Node3D picker
 * M.icon = Texture       -- asset picker filtered to textures (if an extension registers a Texture asset)
 * @endcode
 * Until the inspector or a prefab override assigns a value, the var still holds the marker, which is
 * truthy and has no Node methods. Check `tostring(self.target):sub(1, 8) ~= "NodeType"` before using it,
 * or resolve nodes by name in `init` instead.
 *
 * Prints as `NodeType(toast::Node3D)` or `AssetType(texture)`.
 */
struct TypeMarker {
	/// Whether the marker names a node type or an asset type
	enum class Kind : u8 {
		node,                   ///< A reflected node type
		asset                   ///< An asset type name as the asset manager knows it
	} kind;                   ///< Which registry type_name refers to
	std::string type_name;    ///< Fully qualified node type or asset type; empty means "any"
	std::string schema;       ///< For `Schemas.<name>` (type `data`): the schema's uid, so pickers list only its data files

	                          /// @return The `__tostring` text, e.g. `NodeType(any)`
	[[nodiscard]]
	auto toString() const -> std::string {
		if (kind == Kind::node) {
			return std::format("NodeType({})", type_name.empty() ? "any" : type_name);
		}
		return std::format("AssetType({})", type_name.empty() ? "any" : type_name);
	}
};

/**
 * @brief RGB color as Lua's `color3(r, g, b)`
 *
 * It's a vec3 underneath, but a separate type so a script var declared as `color3(1, 0, 0)` gets a color
 * picker in the inspector instead of three number boxes. Anywhere a vec3 is expected a color3 is accepted too.
 */
struct Color3 {
	glm::vec3 rgb {0.0f};    ///< Components, usually 0 to 1

	/// Black
	Color3() = default;

	/**
	 * @brief Builds a color from its components
	 * @param r Red
	 * @param g Green
	 * @param b Blue
	 */
	Color3(f32 r, f32 g, f32 b) : rgb(r, g, b) { }

	/// Wraps an existing vec3
	/// @param v Components
	explicit Color3(const glm::vec3& v) : rgb(v) { }

	/// @return The `__tostring` text, `color3(r, g, b)`
	[[nodiscard]]
	auto toString() const -> std::string {
		return std::format("color3({}, {}, {})", rgb.r, rgb.g, rgb.b);
	}
};

/// RGBA color as Lua's `color4(r, g, b, a)`; the vec4 counterpart of Color3
struct Color4 {
	glm::vec4 rgba {0.0f};    ///< Components, usually 0 to 1

	/// Transparent black
	Color4() = default;

	/**
	 * @brief Builds a color from its components
	 * @param r Red
	 * @param g Green
	 * @param b Blue
	 * @param a Alpha
	 */
	Color4(f32 r, f32 g, f32 b, f32 a) : rgba(r, g, b, a) { }

	/// Wraps an existing vec4
	/// @param v Components
	explicit Color4(const glm::vec4& v) : rgba(v) { }

	/// @return The `__tostring` text, `color4(r, g, b, a)`
	[[nodiscard]]
	auto toString() const -> std::string {
		return std::format("color4({}, {}, {}, {})", rgba.r, rgba.g, rgba.b, rgba.a);
	}
};

}

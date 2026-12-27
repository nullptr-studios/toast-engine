// ============================================================
// AUTO-GENERATED FILE - DO NOT MODIFY DIRECTLY
// Changes will not persist
// ============================================================

/**
 * @file dummy.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief Types of the dummy game, a tiny extension that touches every kind of reflected type once
 *
 * The root `layout` target builds it next to the engine and copies these
 * headers into the build folder, so a fresh build always has one working
 * extension to try the editor, the player and the generator on. Each type
 * exists to exercise one path: a Lua value struct, a hidden interface node,
 * a node that inherits reflected fields, a ticking node with a reflected
 * method, and an asset type with an importer.
 *
 * @ingroup api_tool_dummy
 * @see @ref manual_extensions
 */

#pragma once

#include <memory>
#include <string>
#include <toast/assets/asset_type.hpp>
#include <toast/world/node.hpp>
#include <toast/world/node_3d.hpp>

namespace dummy {

struct [[ToastStruct]] Score {
	i32 points = 0;
	f32 multiplier = 1.0F;
};

class [[ToastNode, Hidden, Interface]] DUMMY_API Shape : public toast::Node3D {
public:
	[[Reflect]]
	f32 size = 1.0F;
};

class [[ToastNode]] DUMMY_API Square : public Shape { };

class [[ToastNode, Icon("Timer")]] DUMMY_API Counter : public toast::Node {
public:
	[[Reflect]]
	i32 ticks = 0;

	[[Reflect]]
	f32 speed = 1.0F;

	void tick();

	[[Reflect]]
	auto score() const -> Score;
};

class [[ToastAsset(Extension(".tnote"), Name("Note"), Icon("sticky-note"), Category("Dummy"))]] DUMMY_API Note
    : public assets::Asset {
public:
	struct [[ToastStruct]] ImportSettings {
		bool uppercase = false;
	};

	explicit Note(std::string text) : m_text(std::move(text)) { }

	[[nodiscard]]
	auto type() const -> std::string_view override {
		return "note";
	}

	[[nodiscard]]
	auto text() const -> const std::string& {
		return m_text;
	}

	static auto load(std::vector<u8> bytes) -> std::unique_ptr<Note>;

	void reload(std::vector<u8> bytes);

	static auto create() -> std::vector<u8>;

	static auto import(assets::ImportContext& ctx, const ImportSettings& settings) -> assets::ImportResult;

private:
	std::string m_text;
};

}

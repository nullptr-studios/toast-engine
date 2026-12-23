/**
 * @file script.hpp
 * @author Xein
 * @date 10 Jul 2026
 * @brief Script: a Lua source file as an asset (type id `script`, extension `.lua`)
 * @ingroup api_assets
 */

#pragma once

#include <toast/assets/core_types.hpp>
#include <toast/types.hpp>

namespace assets {

/**
 * @brief The raw bytes of a `.lua` file, compiling and running it is the script runtime's job
 *
 * Nodes list their scripts as `Handle<Script>` in `m_scripts`. On hot reload the bytes are swapped
 * in place and event::ScriptAssetReloaded tells node owners to rebuild the runtimes that use it,
 * but only while editing, not while a game runs. "Create" in the asset browser writes this template:
 * @code{.lua}
 * ---@class Script
 * local script = {}
 *
 * function script:init()
 * end
 *
 * function script:tick()
 * end
 *
 * return script
 * @endcode
 *
 * @see @ref scripting_overview
 */
class TOAST_API Script : public Asset {
public:
	/// @param data  File contents
	explicit Script(std::vector<u8> data) : m_data(std::move(data)) { }

	/// @brief Returns `"script"`
	/// @return The type id
	[[nodiscard]]
	auto type() const -> std::string_view override {
		return "script";
	}

	/// @brief Returns the Lua source
	/// @return The bytes, not null-terminated
	[[nodiscard]]
	auto get() const noexcept -> const std::vector<u8>& {
		return m_data;
	}

	/**
	 * @brief Replaces the source, used by hot reload
	 * @param data  New contents
	 * @mainthread References from get() are invalidated.
	 */
	void setData(std::vector<u8> data) noexcept { m_data = std::move(data); }

private:
	std::vector<u8> m_data;    ///< Lua source bytes
};

}

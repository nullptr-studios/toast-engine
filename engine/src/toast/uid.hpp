/**
 * @file uid.hpp
 * @author Xein
 * @date 29 Apr 2026
 * @brief 64-bit unique ids for nodes and assets, written as 11-character base64url text
 * @ingroup api_util
 */

#pragma once

#include <format>
#include <toast/export.hpp>
#include <toast/types.hpp>

namespace assets {
class Prefab;
}

namespace toast {

/**
 * @brief A 64-bit id, 0 means "none"
 *
 * In files and logs it's 11 base64url characters (`A-Z a-z 0-9 - _`), most
 * significant bits first; 0 is `AAAAAAAAAAA`. A default-constructed UID is 0;
 * call make() for a fresh one.
 *
 * @code
 * const toast::UID id = toast::UID::make();
 * TOAST_INFO("Save", "Spawned {}", id);              // std::format support
 * const u64 back = toast::UID::fromString(id.get());  // == id.data()
 * @endcode
 *
 * Ids are random-looking (a mixed clock reading plus a counter), not
 * guaranteed unique across machines, but collisions are unlikely enough for
 * project files.
 */
struct TOAST_API UID {
	friend class Engine;
	friend class INodeOwner;
	friend class assets::Prefab;

	/// Makes the zero id, which means "none"
	UID();

	/**
	 * @brief Wraps a raw value
	 * @param val  The value
	 */
	UID(u64 val) : value(val) { }

	/// Same as get()
	operator std::string() const noexcept;
	/**
	 * @brief Orders by raw value
	 * @param other  The other id
	 * @return The ordering of the two raw values
	 */
	auto operator<=>(const UID& other) const noexcept -> std::strong_ordering;
	/**
	 * @brief Compares raw values
	 * @param other  The other id
	 * @return True if both hold the same raw value
	 */
	auto operator==(const UID& other) const noexcept -> bool;

	/**
	 * @brief Returns the 11-character text form
	 * @return The value encoded by toString()
	 */
	[[nodiscard]]
	auto get() const noexcept -> std::string;

	/**
	 * @brief Returns the raw value
	 * @return The 64-bit value; 0 for an empty id
	 */
	[[nodiscard]]
	auto data() const noexcept -> u64;

	/**
	 * @brief Encodes a raw value as 11 base64url characters
	 * @param uid  The raw value
	 * @return The 11 characters, without padding
	 */
	static auto toString(u64 uid) -> std::string;

	/**
	 * @brief Decodes the text form, standard base64's `+` and `/` are accepted too
	 * @param b64  11 characters, or empty
	 * @return The value, empty text gives 0 quietly; a wrong length or a bad
	 *         character logs an error and gives 0
	 */
	static auto fromString(std::string_view b64) -> u64;

	/**
	 * @brief Generates a new id
	 * @return The id
	 * @threadsafe
	 */
	static auto make() -> UID;

private:
	/// Replaces the value with a fresh one
	void generate();
	/**
	 * @brief Replaces the value with a decoded one
	 * @param b64  Text form
	 */
	void assign(std::string_view b64);
	u64 value;    ///< The raw id
};

}

/// Lets `std::format` print a UID as its text form
template<>
struct std::formatter<toast::UID> : std::formatter<std::string> {
	/**
	 * @brief Formats @p uid like the string from UID::get()
	 * @param uid  The id
	 * @param ctx  Format context
	 * @return The output iterator
	 */
	auto format(const toast::UID& uid, std::format_context& ctx) const {
		return std::formatter<std::string>::format(uid.get(), ctx);
	}
};

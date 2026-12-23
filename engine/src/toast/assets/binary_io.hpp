/**
 * @file binary_io.hpp
 * @author dario
 * @date 13 Nov 2026
 * @api TOAST_API
 * @brief Tiny little-endian-by-accident binary reader and writer for asset formats
 * @ingroup api_assets
 *
 * Values are memcpy'd in host byte order, so files written on one platform only read back on one
 * with the same endianness and padding. Every target we ship is little-endian x64 or ARM64, so
 * this hasn't mattered yet. Strings and arrays are prefixed with a `u32` count.
 *
 * Extensions use these for their own binary assets. Prefab has its own copy of the same idea.
 */

#pragma once

#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <toast/types.hpp>
#include <type_traits>
#include <vector>

namespace assets::_detail {

/**
 * @brief Reads trivially copyable values from a byte span, front to back
 *
 * It never throws. Reading past the end returns a value-initialized result and sets a sticky
 * overflow flag, so you can read a whole header and check overflowed() once at the end.
 *
 * @code
 * assets::_detail::Reader reader(bytes);
 * const auto version = reader.read<u16>();
 * auto name = reader.readString();
 * auto weights = reader.readArray<f32>();
 * if (reader.overflowed()) {
 *     return nullptr;    // truncated file
 * }
 * @endcode
 */
class Reader {
public:
	/// @param data  Bytes to read, not copied; must outlive the reader
	explicit Reader(std::span<const u8> data) : m_data(data) { }

	/**
	 * @brief Reads one @p T
	 * @tparam T  Trivially copyable type
	 * @return The value, or `T{}` if there aren't enough bytes left
	 */
	template<typename T>
	auto read() -> T {
		static_assert(std::is_trivially_copyable_v<T>);
		if (m_offset + sizeof(T) > m_data.size()) {
			m_overflowed = true;
			return T {};
		}
		T value {};
		std::memcpy(&value, m_data.data() + m_offset, sizeof(T));
		m_offset += sizeof(T);
		return value;
	}

	/// @brief Reads a `u32` length followed by that many bytes
	/// @return The string, or empty on overflow
	auto readString() -> std::string {
		const auto length = read<u32>();
		if (m_overflowed || m_offset + length > m_data.size()) {
			m_overflowed = true;
			return {};
		}
		std::string value(reinterpret_cast<const char*>(m_data.data() + m_offset), length);
		m_offset += length;
		return value;
	}

	/**
	 * @brief Reads a `u32` count followed by that many @p T, in one memcpy
	 * @tparam T  Trivially copyable element type
	 * @return The elements, or empty on overflow
	 */
	template<typename T>
	auto readArray() -> std::vector<T> {
		const auto count = read<u32>();
		if (m_overflowed || m_offset + (static_cast<usize>(count) * sizeof(T)) > m_data.size()) {
			m_overflowed = true;
			return {};
		}
		std::vector<T> values(count);
		if (count > 0) {
			std::memcpy(values.data(), m_data.data() + m_offset, static_cast<usize>(count) * sizeof(T));
			m_offset += static_cast<usize>(count) * sizeof(T);
		}
		return values;
	}

	/// @brief Tells you whether any read ran past the end
	/// @return True once any read came up short; stays true
	[[nodiscard]]
	auto overflowed() const -> bool {
		return m_overflowed;
	}

private:
	std::span<const u8> m_data;    ///< The input
	usize m_offset = 0;            ///< Next byte to read
	bool m_overflowed = false;     ///< Sticky overflow flag
};

/// Appends values to a growing byte buffer in the same layout Reader expects
class Writer {
public:
	/**
	 * @brief Appends the raw bytes of @p value
	 * @tparam T     Trivially copyable type
	 * @param value  Value to write
	 */
	template<typename T>
	void write(const T& value) {
		static_assert(std::is_trivially_copyable_v<T>);
		const auto* bytes = reinterpret_cast<const u8*>(&value);
		m_data.insert(m_data.end(), bytes, bytes + sizeof(T));
	}

	/// @brief Appends a `u32` length and the string's bytes (no terminator)
	/// @param value  String to write
	void writeString(const std::string& value) {
		write(static_cast<u32>(value.size()));
		m_data.insert(m_data.end(), value.begin(), value.end());
	}

	/**
	 * @brief Appends a `u32` count and the elements' raw bytes
	 * @tparam T      Trivially copyable element type
	 * @param values  Elements to write
	 */
	template<typename T>
	void writeArray(const std::vector<T>& values) {
		write(static_cast<u32>(values.size()));
		if (!values.empty()) {
			const auto* bytes = reinterpret_cast<const u8*>(values.data());
			m_data.insert(m_data.end(), bytes, bytes + (values.size() * sizeof(T)));
		}
	}

	/// @brief Moves the buffer out, leaving the writer empty
	/// @return Everything written so far
	auto take() -> std::vector<u8> { return std::move(m_data); }

private:
	std::vector<u8> m_data;    ///< Output buffer
};

}

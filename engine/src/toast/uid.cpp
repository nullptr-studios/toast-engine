/**
 * @file uid.cpp
 * @ingroup api_util
 */

#include "uid.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <toast/log.hpp>

namespace _detail {
/// base64url alphabet
constexpr auto charset = std::to_array("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_");
static std::atomic<u64> offset = 0;    ///< Added to each generated id so two ids made in the same clock tick still differ
}

using namespace ::_detail;

namespace toast {

auto UID::toString(u64 uid) -> std::string {
	// on uid = 0 this will return "AAAAAAAAAAA"

	std::string result;
	result.reserve(11);

	// extract bytes
	std::array<u8, 8> b;
	for (int i = 0; i < 8; ++i) {
		b[i] = static_cast<u8>(uid >> (56 - (i * 8)));
	}

	// Standard base64 in groups of 3 bytes -> 4 characters
	// 8 bytes are two full groups plus 2 leftover bytes, which give 3 characters with the
	// last one padded by two zero bits
	// No '=', the length is fixed
	result += charset[b[0] >> 2];
	result += charset[((b[0] & 0x03) << 4) | (b[1] >> 4)];
	result += charset[((b[1] & 0x0f) << 2) | (b[2] >> 6)];
	result += charset[b[2] & 0x3f];

	result += charset[b[3] >> 2];
	result += charset[((b[3] & 0x03) << 4) | (b[4] >> 4)];
	result += charset[((b[4] & 0x0f) << 2) | (b[5] >> 6)];
	result += charset[b[5] & 0x3f];

	result += charset[b[6] >> 2];
	result += charset[((b[6] & 0x03) << 4) | (b[7] >> 4)];
	result += charset[(b[7] & 0x0f) << 2];

	return result;
}

auto UID::fromString(std::string_view b64) -> u64 {
	static constexpr auto rev_table = []() {
		std::array<u8, 256> table {};
		table.fill(0xFF);
		for (u8 i = 0; i < 64; ++i) {
			table[static_cast<u8>(charset[i])] = i;
		}
		// just in case convert from standard b64 to b64url
		table[static_cast<u8>('+')] = 62;
		table[static_cast<u8>('/')] = 63;
		return table;
	}();

	// empty "" UID is intended, don't show error
	if (b64.empty()) {
		return 0;
	}

	if (b64.size() != 11) {
		TOAST_ERROR("UID", "Error parsing UID \"{}\"", b64);
		return 0;
	}

	std::array<u64, 11> b {};
	for (usize i = 0; i < 11; ++i) {
		b[i] = rev_table[static_cast<u8>(b64[i])];
		if (b[i] == 0xFF) {
			TOAST_ERROR("UID", "Invalid character in UID {}", b64);
			return 0;
		}
	}

	const u64 b0 = b[0], b1 = b[1], b2 = b[2], b3 = b[3], b4 = b[4], b5 = b[5];
	const u64 b6 = b[6], b7 = b[7], b8 = b[8], b9 = b[9], b10 = b[10];

	// The reverse of toString:
	// each line rebuilds one byte from the 6-bit values, most significant byte first
	// The two padding bits of the last character are dropped, so a few different strings decode to the same id
	u64 uid = 0;
	uid |= (b0 << 2 | b1 >> 4) << 56;
	uid |= ((b1 & 0xF) << 4 | b2 >> 2) << 48;
	uid |= ((b2 & 0x3) << 6 | b3) << 40;
	uid |= (b4 << 2 | b5 >> 4) << 32;
	uid |= ((b5 & 0xF) << 4 | b6 >> 2) << 24;
	uid |= ((b6 & 0x3) << 6 | b7) << 16;
	uid |= (b8 << 2 | b9 >> 4) << 8;
	uid |= ((b9 & 0xF) << 4 | b10 >> 2);

	return uid;
}

void UID::generate() {
	using namespace std::chrono;
	auto t = static_cast<u64>(high_resolution_clock::now().time_since_epoch().count());

	// SplitMix64's magic:
	// scrambles the clock so ids made close together don't share prefixes
	// The atomic offset separates ids from the same tick
	t = (t ^ (t >> 30)) * 0xbf58476d1ce4e5b9ULL;
	t = (t ^ (t >> 27)) * 0x94d049bb133111ebULL;
	t = (t ^ (t >> 31));

	value = t + offset.fetch_add(1, std::memory_order_relaxed);
}

void UID::assign(std::string_view b64) {
	value = fromString(b64);
}

auto UID::make() -> UID {
	UID u;
	u.generate();
	return u;
}

UID::UID() {
	value = 0;
}

UID::operator std::string() const noexcept {
	return get();
}

auto UID::operator<=>(const UID& other) const noexcept -> std::strong_ordering {
	return value <=> other.value;
}

auto UID::operator==(const UID& other) const noexcept -> bool {
	return value == other.value;
}

auto UID::get() const noexcept -> std::string {
	return toString(value);
}

auto UID::data() const noexcept -> u64 {
	return value;
}
}

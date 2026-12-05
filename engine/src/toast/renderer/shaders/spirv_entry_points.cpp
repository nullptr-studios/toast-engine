/**
 * @file spirv_entry_points.cpp
 * @author dario
 * @date 14/08/2026
 */

#include "toast/renderer/shaders/spirv_entry_points.hpp"

#include <cstring>

namespace renderer::spirv {

namespace {

constexpr uint32_t k_spirv_magic = 0x07230203;
/// magic version generator bound schema
constexpr uint32_t k_header_words = 5;
constexpr uint32_t k_op_entry_point = 15;
/// opcode execution model id then the name
constexpr uint32_t k_entry_point_name_word = 3;

}

auto entryPointNames(std::span<const std::byte> spirv, ExecutionModel model) -> std::vector<std::string> {
	std::vector<std::string> names;

	const size_t word_count = spirv.size_bytes() / sizeof(uint32_t);
	if (word_count <= k_header_words || (spirv.size_bytes() % sizeof(uint32_t)) != 0) {
		return names;
	}

	const auto* words = reinterpret_cast<const uint32_t*>(spirv.data());
	if (words[0] != k_spirv_magic) {
		return names;
	}

	for (size_t i = k_header_words; i < word_count;) {
		const uint32_t instruction_words = words[i] >> 16;
		const uint32_t opcode = words[i] & 0xFFFFu;

		if (instruction_words == 0 || i + instruction_words > word_count) {
			break;
		}

		if (opcode == k_op_entry_point && instruction_words > k_entry_point_name_word &&
		    words[i + 1] == static_cast<uint32_t>(model)) {
			const auto* chars = reinterpret_cast<const char*>(&words[i + k_entry_point_name_word]);
			const size_t max_bytes = (instruction_words - k_entry_point_name_word) * sizeof(uint32_t);
			names.emplace_back(chars, ::strnlen(chars, max_bytes));
		}

		i += instruction_words;
	}

	return names;
}

auto resolveEntryPoint(
    std::span<const std::byte> spirv, ExecutionModel model, const std::string& requested, std::string_view debug_name
) -> std::string {
	const auto names = entryPointNames(spirv, model);
	if (names.empty() || std::ranges::find(names, requested) != names.end()) {
		return requested;
	}

	if (names.size() == 1) {
		TOAST_TRACE(
		    "Render", "{}: entry point '{}' not in SPIR-V; using the module's only one, '{}'", debug_name, requested, names[0]
		);
		return names[0];
	}

	TOAST_ERROR(
	    "Render",
	    "{}: entry point '{}' not found and the module declares {} for this stage, so none can be assumed",
	    debug_name,
	    requested,
	    names.size()
	);
	return requested;
}

}

namespace renderer::spirv {

namespace {

/// "TSPB" so it never reads as SPIR-V, whose first word is k_spirv_magic
constexpr uint32_t k_bundle_magic = 0x42505354;

auto readWord(std::span<const std::byte> bytes, size_t offset, uint32_t& out) -> bool {
	if (offset + sizeof(uint32_t) > bytes.size()) {
		return false;
	}
	std::memcpy(&out, bytes.data() + offset, sizeof(uint32_t));
	return true;
}

auto padded(size_t bytes) -> size_t {
	return (bytes + 3) & ~size_t {3};
}

}

auto isBundle(std::span<const std::byte> bytes) -> bool {
	uint32_t magic = 0;
	return readWord(bytes, 0, magic) && magic == k_bundle_magic;
}

auto makeBundle(const std::vector<std::pair<std::string, std::vector<std::byte>>>& entries) -> std::vector<std::byte> {
	std::vector<std::byte> out;
	const auto put_word = [&](uint32_t word) {
		const auto* bytes = reinterpret_cast<const std::byte*>(&word);
		out.insert(out.end(), bytes, bytes + sizeof(uint32_t));
	};
	put_word(k_bundle_magic);
	put_word(static_cast<uint32_t>(entries.size()));
	for (const auto& [name, code] : entries) {
		put_word(static_cast<uint32_t>(name.size()));
		const auto* chars = reinterpret_cast<const std::byte*>(name.data());
		out.insert(out.end(), chars, chars + name.size());
		out.resize(padded(out.size()), std::byte {0});
		put_word(static_cast<uint32_t>(code.size()));
		out.insert(out.end(), code.begin(), code.end());
		out.resize(padded(out.size()), std::byte {0});
	}
	return out;
}

auto bundleEntry(std::span<const std::byte> bytes, std::string_view entry) -> std::span<const std::byte> {
	uint32_t count = 0;
	if (!isBundle(bytes) || !readWord(bytes, sizeof(uint32_t), count)) {
		return {};
	}
	size_t offset = 2 * sizeof(uint32_t);
	for (uint32_t i = 0; i < count; ++i) {
		uint32_t name_bytes = 0;
		if (!readWord(bytes, offset, name_bytes) || offset + sizeof(uint32_t) + name_bytes > bytes.size()) {
			return {};
		}
		const std::string_view name(reinterpret_cast<const char*>(bytes.data() + offset + sizeof(uint32_t)), name_bytes);
		offset = padded(offset + sizeof(uint32_t) + name_bytes);
		uint32_t code_bytes = 0;
		if (!readWord(bytes, offset, code_bytes) || offset + sizeof(uint32_t) + code_bytes > bytes.size()) {
			return {};
		}
		if (name == entry) {
			return bytes.subspan(offset + sizeof(uint32_t), code_bytes);
		}
		offset = padded(offset + sizeof(uint32_t) + code_bytes);
	}
	return {};
}

}

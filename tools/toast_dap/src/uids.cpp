/**
 * @file uids.cpp
 * @ingroup api_tool_dap
 */

#include "uids.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <fstream>
#include <set>
#include <toml++/toml.hpp>

namespace toast_dap {

namespace fs = std::filesystem;

namespace _detail {

constexpr std::string_view k_digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
constexpr size_t k_length = 11;
constexpr auto k_rescan = std::chrono::seconds(5);

static auto trim(std::string_view text) -> std::string_view {
	const size_t first = text.find_first_not_of(" \t\r");
	return first == std::string_view::npos ? std::string_view {} : text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

template<typename T>
static auto number(std::string_view text, int base = 10) -> std::optional<std::uint64_t> {
	T value = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, base);
	return error == std::errc {} && end == text.data() + text.size() ? std::optional(static_cast<std::uint64_t>(value))
	                                                                 : std::nullopt;
}

}

using namespace _detail;

auto UidResolver::format(std::uint64_t uid) -> std::string {
	std::string text;
	for (int shift = 58; shift >= 0; shift -= 6) {
		text += k_digits[(uid >> shift) & 63];
	}
	return text + k_digits[(uid << 2) & 63];    // 4 bits left, padded to 6
}

auto UidResolver::parse(std::string_view text) -> std::optional<std::uint64_t> {
	if (text.size() >= 2 && text.front() == '"' && text.back() == '"') {
		text = text.substr(1, text.size() - 2);
	}
	if (text.size() == k_length) {
		std::uint64_t uid = 0;
		for (size_t i = 0; i < k_length; ++i) {
			char c = text[i];
			if (c == '+') {
				c = '-';
			} else if (c == '/') {
				c = '_';
			}
			const size_t digit = k_digits.find(c);
			if (digit == std::string_view::npos) {
				return std::nullopt;
			}
			uid = i + 1 < k_length ? uid << 6 | digit : uid << 4 | digit >> 2;
		}
		return uid;
	}
	if (text.starts_with("0x")) {
		return number<std::uint64_t>(text.substr(2), 16);
	}
	return text.starts_with('-') ? number<std::int64_t>(text) : number<std::uint64_t>(text);
}

void UidResolver::setNodes(std::vector<DebugUid> nodes) {
	m_nodes = std::move(nodes);
	std::ranges::stable_sort(m_nodes, {}, &DebugUid::uid);
}

auto UidResolver::find(std::uint64_t uid) -> std::optional<UidTarget> {
	if (uid == 0) {
		return std::nullopt;
	}
	if (!m_scanned_once) {
		scan();
	}
	if (const auto asset = m_assets.find(uid); asset != m_assets.end()) {
		return asset->second;
	}
	if (const auto nodes = std::ranges::equal_range(m_nodes, uid, {}, &DebugUid::uid); !nodes.empty()) {
		UidTarget target {.label = nodes.front().path, .file = {}};
		// instances of a prefab share the UIDs written in its file
		// while playing, so do the scene and its copy, at one path
		std::set<std::string_view> paths;
		for (const DebugUid& node : nodes) {
			paths.insert(node.path);
		}
		if (paths.size() > 1) {
			target.label += std::format(" (or {} more)", paths.size() - 1);
		}
		if (const auto prefab = m_assets.find(nodes.front().prefab); prefab != m_assets.end()) {
			target.file = prefab->second.file;
			target.line = lineOf(target.file, uid);
		}
		return target;
	}
	if (std::chrono::steady_clock::now() - m_scanned > k_rescan) {
		scan();
		if (const auto asset = m_assets.find(uid); asset != m_assets.end()) {
			return asset->second;
		}
	}
	return std::nullopt;
}

void UidResolver::scan() {
	m_scanned = std::chrono::steady_clock::now();
	m_scanned_once = true;
	m_assets.clear();
	for (const auto& [prefix, folder] : m_sources->roots()) {
		std::error_code error;
		fs::recursive_directory_iterator each(folder, fs::directory_options::skip_permission_denied, error);
		for (; !error && each != fs::recursive_directory_iterator(); each.increment(error)) {
			if (each->path().extension() != ".meta") {
				continue;
			}
			std::ifstream stream(each->path());
			std::optional<std::string> text;
			try {
				text = toml::parse(stream)["uid"].value<std::string>();
			} catch (const toml::parse_error&) {
				continue;    // the editor reports it
			}
			const auto uid = parse(text.value_or(""));
			if (!uid || *uid == 0) {
				continue;
			}
			fs::path file = each->path();
			file.replace_extension();
			m_assets.try_emplace(*uid, prefix + toUtf8(file.lexically_relative(folder)), file);
		}
	}
}

auto UidResolver::lineOf(const fs::path& file, std::uint64_t uid) -> int {
	std::error_code error;
	const auto written = fs::last_write_time(file, error);
	const auto known = m_lines.find(file);
	Lines& lines = known != m_lines.end() ? known->second : m_lines[file];
	if (known == m_lines.end() || lines.written != written) {
		lines = {.written = written, .by_uid = {}};
		std::ifstream stream(file);
		std::string line;
		for (int n = 1; std::getline(stream, line); ++n) {
			// m_uid @uid = PongBall000
			const std::string_view text = trim(line);
			if (const size_t equals = text.find('='); equals != std::string_view::npos && text.starts_with("m_uid ")) {
				if (const auto found = parse(trim(text.substr(equals + 1)))) {
					lines.by_uid.try_emplace(*found, n);
				}
			}
		}
	}
	const auto found = lines.by_uid.find(uid);
	return found != lines.by_uid.end() ? found->second : 1;
}

}

/**
 * @file model.cpp
 * @ingroup api_console
 */

#include "model.hpp"

#include "commands.hpp"
#include "fuzzy.hpp"
#include "node_command.hpp"
#include "ranking.hpp"
#include "relative.hpp"

#include <algorithm>
#include <cctype>
#include <exception>
#include <format>
#include <optional>
#include <toast/settings/registry.hpp>
#include <toast/settings/text.hpp>
#include <unordered_set>

namespace toast::console {
namespace _detail {

using namespace toast::params;

/// Characters that separate words on a console line
constexpr std::string_view k_whitespace = " \t";

/**
 * @brief Lowercases ASCII
 * @param text  Input
 * @return A lowercased copy
 */
static auto lowered(std::string_view text) -> std::string {
	std::string out {text};
	std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return out;
}

/**
 * @brief Strips spaces and tabs from both ends
 * @param text  Input
 * @return A view into @p text
 */
static auto trim(std::string_view text) -> std::string_view {
	const usize first = text.find_first_not_of(k_whitespace);
	if (first == std::string_view::npos) {
		return {};
	}
	return text.substr(first, text.find_last_not_of(k_whitespace) - first + 1);
}

/**
 * @brief A param's value as text, counting writes still in the queue
 *
 * So `set time.scale 2` followed straight away by `set time.scale ~*2` gives
 * 4, even though the first write hasn't been applied yet.
 *
 * @param param  A param with a group
 * @return The value in toText() form
 */
static auto currentText(const ParamBase& param) -> std::string {
	const std::string path = std::string {param.group()->name()} + "." + std::string {param.id()};
	auto value = Registry::get().pendingValue(path);
	return toText(value ? *value : param.snapshot(), param.type(), param.options());
}

/**
 * @brief Builds a param's full path
 * @param param  A param with a group
 * @return `<group>.<id>`
 */
static auto pathOf(const ParamBase& param) -> std::string {
	return std::string {param.group()->name()} + "." + std::string {param.id()};
}

/**
 * @brief Levenshtein distance, two rows at a time
 * @param a  First string
 * @param b  Second string
 * @return Insertions, deletions and substitutions needed to turn @p a into @p b
 */
static auto editDistance(std::string_view a, std::string_view b) -> usize {
	std::vector<usize> previous(b.size() + 1);
	std::vector<usize> current(b.size() + 1);
	for (usize j = 0; j <= b.size(); ++j) {
		previous[j] = j;
	}
	for (usize i = 1; i <= a.size(); ++i) {
		current[0] = i;
		for (usize j = 1; j <= b.size(); ++j) {
			const usize substitute = previous[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1);
			current[j] = std::min({previous[j] + 1, current[j - 1] + 1, substitute});
		}
		std::swap(previous, current);
	}
	return previous[b.size()];
}

/**
 * @brief Finds up to three param paths close to a mistyped one, for "did you mean"
 * @param typed  The path that wasn't found
 * @return Paths within max(2, length / 5) edits, closest first
 */
static auto closeMatches(std::string_view typed) -> std::vector<std::string> {
	/// A path and its distance from what was typed
	struct Candidate {
		std::string path;    ///< `<group>.<id>`
		usize distance;      ///< editDistance() to the typed path
	};

	// Allow roughly one typo per five characters, but always at least two,
	// so short paths still get suggestions. Every param is checked; there
	// are only a few hundred.
	std::vector<Candidate> candidates;
	const usize allowed = std::max<usize>(2, typed.size() / 5);
	for (const GroupBase* group : Registry::get().groups()) {
		for (const ParamBase* param : group->params()) {
			std::string path = pathOf(*param);
			const usize distance = editDistance(typed, path);
			if (distance <= allowed) {
				candidates.push_back({std::move(path), distance});
			}
		}
	}
	std::ranges::sort(candidates, [](const Candidate& a, const Candidate& b) {
		return a.distance != b.distance ? a.distance < b.distance : a.path < b.path;
	});
	std::vector<std::string> out;
	for (usize i = 0; i < candidates.size() && i < 3; ++i) {
		out.push_back(std::move(candidates[i].path));
	}
	return out;
}

/**
 * @brief Joins items as "a, b or c"
 * @param items  Items
 * @return The text
 */
static auto joinWithOr(const std::vector<std::string>& items) -> std::string {
	std::string out;
	for (size_t i = 0; i < items.size(); ++i) {
		if (i > 0) {
			out += i + 1 == items.size() ? " or " : ", ";
		}
		out += items[i];
	}
	return out;
}

/**
 * @brief Lists the words that can complete a param's value
 * @param param  The param
 * @return `true`/`false` for booleans, option names for integers, otherwise nothing
 */
static auto valueNames(const ParamBase& param) -> std::vector<std::string> {
	std::vector<std::string> names;
	if (param.isArray()) {
		return names;
	}
	if (param.type() == Type::boolean) {
		return {"true", "false"};
	}
	if (param.type() == Type::integer) {
		for (const auto option : param.options()) {
			names.emplace_back(option);
		}
	}
	return names;
}

/// The pseudo-group render passes appear under in `set`
constexpr std::string_view k_pass_scope = "renderer.pass";

/// A render pass as `set` sees it
struct PassEntry {
	std::string slug;       ///< Slug of the display name, e.g. `shadow_map`
	bool enabled = true;    ///< True if any pass with this slug is on
};

/// @brief Makes a slug: lowercase alphanumerics, other runs become one `_`, no trailing `_`
/// @param name Display name
/// @return The slug
static auto slugOf(std::string_view name) -> std::string {
	std::string out;
	for (const unsigned char c : name) {
		if (std::isalnum(c) != 0) {
			out += static_cast<char>(std::tolower(c));
		} else if (!out.empty() && out.back() != '_') {
			out += '_';
		}
	}
	while (!out.empty() && out.back() == '_') {
		out.pop_back();
	}
	return out;
}

/**
 * @brief Lists the render passes by slug
 *
 * Passes whose names slug the same are merged into one entry, which is on
 * if any of them is. Setting it later sets all of them.
 *
 * @param control  The renderer's hooks
 * @return The passes; empty when no renderer installed hooks
 */
static auto passEntries(const PassControl& control) -> std::vector<PassEntry> {
	std::vector<PassEntry> out;
	if (!control.list) {
		return out;
	}
	for (const auto& [name, enabled] : control.list()) {
		std::string slug = slugOf(name);
		if (slug.empty()) {
			continue;
		}
		const auto same = std::ranges::find_if(out, [&](const PassEntry& entry) { return entry.slug == slug; });
		if (same != out.end()) {
			same->enabled = same->enabled || enabled;
		} else {
			out.push_back({std::move(slug), enabled});
		}
	}
	return out;
}

/// @brief Recognizes `renderer.pass.SLUG` and `render.pass.SLUG`, any case
/// @param path The typed path
/// @return The lowercased slug, or nothing
static auto passSlugOf(std::string_view path) -> std::optional<std::string> {
	for (const std::string_view prefix : {"renderer.pass.", "render.pass."}) {
		if (path.size() >= prefix.size() && lowered(path.substr(0, prefix.size())) == prefix) {
			return lowered(path.substr(prefix.size()));
		}
	}
	return std::nullopt;
}

/**
 * @brief Completes the arguments of `set`
 * @param line    The line after the word `set`
 * @param cursor  Cursor offset within @p line
 * @param passes  Current render passes
 * @return Suggestions, with offsets relative to @p line
 */
static auto completeSet(std::string_view line, size_t cursor, const std::vector<PassEntry>& passes) -> Completion {
	// Two modes, picked by where the cursor is
	// Past the path word we're completing a value
	// The hint is the current value and the entries are the value names, if the type has any
	// Inside the path word we're completing a path, one dotted level at a time
	cursor = std::min(cursor, line.size());
	Completion completion;

	const usize word_begin = std::min(line.find_first_not_of(k_whitespace), line.size());
	usize word_end = line.find_first_of(k_whitespace, word_begin);
	if (word_end == std::string_view::npos) {
		word_end = line.size();
	}

	if (cursor > word_end) {
		const std::string_view path = line.substr(word_begin, word_end - word_begin);
		const ParamBase* param = Registry::get().find(path);
		std::vector<std::string> names;
		if (param != nullptr) {
			completion.hint = currentText(*param);
			names = valueNames(*param);
		} else if (const auto slug = passSlugOf(path)) {
			const auto pass = std::ranges::find_if(passes, [&](const PassEntry& entry) { return entry.slug == *slug; });
			if (pass == passes.end()) {
				return completion;
			}
			completion.hint = pass->enabled ? "true" : "false";
			names = {"true", "false"};
		} else {
			return completion;
		}
		const size_t argument_begin = std::min(line.find_first_not_of(k_whitespace, word_end), line.size());
		const size_t partial_end = std::max(cursor, argument_begin);
		const std::string_view partial = line.substr(argument_begin, partial_end - argument_begin);
		completion.replace_begin = partial_end == cursor && argument_begin > cursor ? cursor : argument_begin;
		completion.replace_end = partial_end;

		// asset params complete as paths, quoted when they have spaces
		if (param != nullptr && param->type() == Type::asset && !param->isArray() && !param->assetType().empty()) {
			Completion paths = completePath(partial, argument_begin, param->assetType());
			paths.hint = completion.hint;
			return paths;
		}

		std::vector<Scored> scored;
		for (const auto& name : names) {
			if (const auto score = fuzzyScore(partial, name)) {
				scored.push_back({
				  {name, name, {}, EntryKind::value},
          *score
				});
			}
		}
		if (!partial.empty()) {
			rank(scored);
		}
		for (auto& item : scored) {
			completion.entries.push_back(std::move(item.entry));
		}
		return completion;
	}

	// Path mode
	// Everything before the last dot is the scope we're inside, the rest is the partial name
	// Only that last segment is replaced, so accepting `hot_reload` and then `enabled` builds the path piecewise
	const std::string_view typed = line.substr(word_begin, cursor - word_begin);
	const usize last_dot = typed.rfind('.');
	const std::string_view scope = last_dot == std::string_view::npos ? std::string_view {} : typed.substr(0, last_dot);
	const std::string_view partial = last_dot == std::string_view::npos ? typed : typed.substr(last_dot + 1);
	completion.replace_begin = word_begin + (last_dot == std::string_view::npos ? 0 : last_dot + 1);
	completion.replace_end = word_end;

	if (last_dot == std::string_view::npos) {
		std::vector<Scored> groups;
		for (const GroupBase* group : Registry::get().groups()) {
			const std::string name {group->name()};
			if (const auto score = fuzzyScore(partial, name)) {
				groups.push_back({
				  {name, name + ".", {}, EntryKind::group},
          *score
				});
			}
		}
		append(completion.entries, groups);
		return completion;
	}

	if (lowered(scope) == k_pass_scope) {
		std::vector<Scored> entries;
		for (const PassEntry& pass : passes) {
			if (const auto score = fuzzyScore(partial, pass.slug)) {
				entries.push_back({
				  {pass.slug, pass.slug, pass.enabled ? "true" : "false", EntryKind::variable},
          *score
				});
			}
		}
		append(completion.entries, entries);
		return completion;
	}

	const size_t group_dot = scope.find('.');
	const GroupBase* group = Registry::get().findGroup(scope.substr(0, group_dot));
	if (group == nullptr) {
		return completion;
	}
	const std::string inside =
	    group_dot == std::string_view::npos ? std::string {} : std::string {scope.substr(group_dot + 1)} + ".";

	// Inside a group
	// Param ids are flat strings with dots, so we fake the tree
	// An id with no further dot after the scope is a variable
	// One with a dot contributes its next segment as a subgroup, once
	// The renderer group also gets a `pass` subgroup when passes exist
	std::vector<Scored> variables;
	std::vector<Scored> subgroups;
	std::unordered_set<std::string> seen;
	for (const ParamBase* param : group->params()) {
		const std::string_view id = param->id();
		if (!id.starts_with(inside)) {
			continue;
		}
		const std::string_view rest = id.substr(inside.size());
		const usize dot = rest.find('.');
		if (dot == std::string_view::npos) {
			if (const auto score = fuzzyScore(partial, rest)) {
				variables.push_back({
				  {std::string {rest}, std::string {rest}, currentText(*param), EntryKind::variable},
          *score
				});
			}
		} else {
			const std::string name {rest.substr(0, dot)};
			if (const auto score = fuzzyScore(partial, name); score && seen.insert(name).second) {
				subgroups.push_back({
				  {name, name + ".", {}, EntryKind::subgroup},
          *score
				});
			}
		}
	}
	if (lowered(scope) == "renderer" && !passes.empty()) {
		if (const auto score = fuzzyScore(partial, "pass"); score && seen.insert("pass").second) {
			subgroups.push_back({
			  {"pass", "pass.", {}, EntryKind::subgroup},
        *score
			});
		}
	}
	append(completion.entries, variables);
	append(completion.entries, subgroups);
	return completion;
}

}

using namespace _detail;

auto Model::complete(std::string_view line, usize cursor) const -> Completion {
	cursor = std::min(cursor, line.size());
	Completion completion;

	const usize first = std::min(line.find_first_not_of(k_whitespace), line.size());
	usize first_end = line.find_first_of(k_whitespace, first);
	if (first_end == std::string_view::npos) {
		first_end = line.size();
	}

	// the first word is the command
	if (cursor <= first_end) {
		const std::string_view typed = line.substr(first, cursor - first);
		completion.replace_begin = first;
		completion.replace_end = first_end;
		std::vector<Scored> commands;
		for (const std::string_view name : {"set", "node", "show", "hide", "restore", "reload"}) {
			if (const auto score = fuzzyScore(typed, name)) {
				const bool bare = name == "restore" || name == "reload";
				commands.push_back({
				  {std::string {name}, bare ? std::string {name} : std::string {name} + " ", {}, EntryKind::command},
          *score
				});
			}
		}
		// commands extensions added; the description shows on the right
		for (const auto& added : console::commands()) {
			if (const auto score = fuzzyScore(typed, added.name)) {
				commands.push_back({
				  {added.name, added.name + " ", added.description, EntryKind::command},
          *score
				});
			}
		}
		append(completion.entries, commands);
		return completion;
	}

	// Past the command
	// Hand off to the command's own completer Note that `pin` and `unpin` complete and run,
	// but aren't offered as commands
	const std::string_view command = line.substr(first, first_end - first);
	if (command == "node" || command == "show" || command == "pin") {
		return completeNode(m_node_root, line, cursor, first_end);
	}
	if (command == "hide" || command == "unpin") {
		return completeHide(line, cursor, first_end);
	}
	if (command == "set") {
		completion = completeSet(line.substr(first_end), cursor - first_end, passEntries(m_passes));
		completion.replace_begin += first_end;
		completion.replace_end += first_end;
		return completion;
	}

	// An added command
	// Its completer sees the arguments up to the cursor, and an accepted entry
	// replaces the word under the cursor
	// Without a completer the usage line is the hint
	if (const Command added = findCommand(command); added.run) {
		const usize args_begin = std::min(line.find_first_not_of(k_whitespace, first_end), cursor);
		const std::string_view typed = line.substr(args_begin, cursor - args_begin);
		usize word = line.find_last_of(k_whitespace, cursor == 0 ? 0 : cursor - 1);
		word = word == std::string_view::npos || word < first_end ? args_begin : word + 1;
		completion.replace_begin = std::min(word, cursor);
		usize word_end = line.find_first_of(k_whitespace, cursor);
		completion.replace_end = word_end == std::string_view::npos ? line.size() : word_end;
		completion.hint = added.usage;
		if (added.complete) {
			completion.entries = added.complete(typed);
		}
	}
	return completion;
}

auto Model::execute(std::string_view raw) -> Result {
	const std::string_view line = trim(raw);
	if (line.empty()) {
		return {true, {}};
	}

	const usize command_end = line.find_first_of(k_whitespace);
	const std::string_view command = line.substr(0, command_end);
	const std::string_view arguments = command_end == std::string_view::npos ? std::string_view {} : trim(line.substr(command_end));

	auto& registry = Registry::get();
	if (command == "restore" && arguments.empty()) {
		registry.requestRestore();
		return {true, "restoring everything from disk"};
	}
	if (command == "reload" && arguments.empty()) {
		if (!m_restart) {
			return {false, "reload is not available yet"};
		}
		return m_restart();
	}
	if (command == "node") {
		return executeNode(m_node_root, arguments);
	}
	if (command == "show" || command == "pin") {
		return pin(arguments);
	}
	if (command == "hide" || command == "unpin") {
		return hide(arguments);
	}
	if (command != "set") {
		if (const Command added = findCommand(command); added.run) {
			try {
				return added.run(arguments);
			} catch (const std::exception& error) { return {false, std::format("{} failed: {}", command, error.what())}; }
		}
		if (registry.find(command) != nullptr) {
			return {false, std::format("did you mean 'set {}'?", line)};
		}
		std::string names = "set, node, show, hide, restore, reload";
		for (const auto& added : console::commands()) {
			names += ", " + added.name;
		}
		return {false, std::format("no command '{}'; there are {}", command, names)};
	}
	if (arguments.empty()) {
		return {false, "usage: set <path> [value]"};
	}

	// `set`: split path from value, try render passes first, then params
	// An unknown path gets "did you mean" suggestions by edit distance
	const usize path_end = arguments.find_first_of(k_whitespace);
	const std::string_view path = arguments.substr(0, path_end);
	const std::string_view value_text = path_end == std::string_view::npos ? std::string_view {} : trim(arguments.substr(path_end));

	if (passSlugOf(path)) {
		return executePass(path, value_text);
	}

	ParamBase* param = registry.find(path);
	if (param == nullptr && path.starts_with("render.")) {
		param = registry.find("renderer." + std::string {path.substr(7)});
	}
	if (param == nullptr) {
		std::string message = std::format("no parameter '{}'", path);
		if (const auto close = closeMatches(path); !close.empty()) {
			message += std::format(", did you mean {}?", joinWithOr(close));
		} else if (!path.contains('.')) {
			message = std::format("no group '{}'", path);
		}
		return {false, std::move(message)};
	}

	if (value_text.empty()) {
		return {true, std::format("{} = {}", path, currentText(*param))};
	}

	// Value pipeline
	// - resolve `~` against the current text
	// - parse
	// - check that asset URIs exist (so a typo isn't silently stored)
	// - check the param takes it
	// - queue it for the runtime layer
	// The echoed value is the parsed one, so `set x on` answers `x = true`
	std::string resolved;
	std::string_view text = value_text;
	if (hasRelative(text)) {
		if (param->isArray()) {
			return {false, std::format("{}: a list cannot be written relative to itself", path)};
		}
		auto worked_out = resolveRelative(text, currentText(*param), param->type());
		if (!worked_out) {
			return {false, std::format("{}: {}", path, worked_out.error())};
		}
		resolved = std::move(*worked_out);
		text = resolved;
	}

	auto value = fromText(text, param->type(), param->isArray(), param->options());
	if (!value) {
		return {false, std::format("{}: {}", path, value.error())};
	}

	if (param->type() == Type::asset && m_asset_check) {
		const auto check = [&](const Scalar& scalar) {
			const auto* asset = std::get_if<AssetRef>(&scalar);
			return asset == nullptr || asset->uri.empty() || m_asset_check(asset->uri);
		};
		const auto missing = [&]() -> std::string {
			if (const auto* scalar = std::get_if<Scalar>(&*value)) {
				return check(*scalar) ? std::string {} : std::get<AssetRef>(*scalar).uri;
			}
			for (const auto& item : std::get<std::vector<Scalar>>(*value)) {
				if (!check(item)) {
					return std::get<AssetRef>(item).uri;
				}
			}
			return {};
		}();
		if (!missing.empty()) {
			return {false, std::format("{}: no asset '{}'", path, missing)};
		}
	}

	if (!param->accepts(*value)) {
		return {false, std::format("{}: that is not a value it can take", path)};
	}
	const std::string shown = toText(*value, param->type(), param->options());
	registry.request(pathOf(*param), std::move(*value), Layer::runtime);
	return {true, std::format("{} = {}", path, shown)};
}

auto Model::executePass(std::string_view path, std::string_view value_text) -> Result {
	const std::string slug = *passSlugOf(path);
	const std::vector<PassEntry> passes = passEntries(m_passes);
	const auto pass = std::ranges::find_if(passes, [&](const PassEntry& entry) { return entry.slug == slug; });
	if (pass == passes.end()) {
		if (passes.empty()) {
			return {false, "no render passes yet; the renderer is not running"};
		}
		std::string names;
		for (const PassEntry& entry : passes) {
			names += names.empty() ? "" : ", ";
			names += entry.slug;
		}
		return {false, std::format("no render pass '{}'; there are {}", slug, names)};
	}

	const std::string canonical = "renderer.pass." + slug;
	if (value_text.empty()) {
		return {true, std::format("{} = {}", canonical, pass->enabled)};
	}

	const std::string word = lowered(value_text);
	bool enabled = false;
	if (word == "true" || word == "on" || word == "1") {
		enabled = true;
	} else if (word != "false" && word != "off" && word != "0") {
		return {false, std::format("{}: '{}' is not true or false", canonical, value_text)};
	}

	for (const auto& [name, was_enabled] : m_passes.list()) {
		if (slugOf(name) == slug) {
			m_passes.set(name, enabled);
		}
	}
	return {true, std::format("{} = {}", canonical, enabled)};
}

void Model::setPassControl(PassControl control) {
	m_passes = std::move(control);
}

void Model::setRestart(std::function<Result()> restart) {
	m_restart = std::move(restart);
}

auto Model::describe(const Pin& pin) const -> std::pair<std::string, std::string> {
	if (pin.parameter) {
		const ParamBase* param = Registry::get().find(pin.spec);
		return {pin.spec, param != nullptr ? currentText(*param) : std::string {"?"}};
	}
	const Result described = describeNode(m_node_root, pin.spec);
	if (!described.ok) {
		return {pin.spec, std::format("({})", described.message)};
	}
	const usize split = described.message.find(" = ");
	if (split == std::string::npos) {
		return {pin.spec, described.message};
	}
	return {described.message.substr(0, split), described.message.substr(split + 3)};
}

auto Model::pinnedLines() const -> std::vector<std::string> {
	std::vector<std::string> lines;
	lines.reserve(m_pins.size());
	for (const Pin& pin : m_pins) {
		const auto [label, value] = describe(pin);
		lines.push_back(std::format("{} = {}", label, value));
	}
	return lines;
}

auto Model::pin(std::string_view spec) -> Result {
	spec = trim(spec);
	if (spec.empty()) {
		return {false, "usage: show <node>.<variable>   or   show <parameter>"};
	}
	const std::string wanted = lowered(spec);
	if (std::ranges::any_of(m_pins, [&](const Pin& pin) { return lowered(pin.spec) == wanted; })) {
		return {false, std::format("{} is already shown", spec)};
	}
	if (Registry::get().find(spec) != nullptr) {
		m_pins.push_back({std::string {spec}, true});
		return {true, std::format("showing {}", spec)};
	}
	Result described = describeNode(m_node_root, spec);
	if (!described.ok) {
		return described;
	}
	m_pins.push_back({std::string {spec}, false});
	return {true, std::format("showing {}", spec)};
}

auto Model::hide(std::string_view spec) -> Result {
	spec = trim(spec);
	if (spec.empty()) {
		if (m_pins.empty()) {
			return {true, "nothing is shown"};
		}
		std::string list;
		for (const Pin& pin : m_pins) {
			list += list.empty() ? "" : ", ";
			list += pin.spec;
		}
		return {true, std::format("shown: {}", list)};
	}
	if (spec == "all" || spec == "*") {
		m_pins.clear();
		return {true, "nothing is shown any more"};
	}
	const std::string wanted = lowered(spec);
	const auto at = std::ranges::find_if(m_pins, [&](const Pin& pin) { return lowered(pin.spec) == wanted; });
	if (at == m_pins.end()) {
		return {false, std::format("{} is not shown", spec)};
	}
	const std::string name = at->spec;
	m_pins.erase(at);
	return {true, std::format("hid {}", name)};
}

auto Model::completeHide(std::string_view line, usize cursor, usize base) const -> Completion {
	Completion completion;
	const usize begin = std::min(line.find_first_not_of(k_whitespace, std::min(base, line.size())), line.size());
	cursor = std::clamp(cursor, begin, line.size());
	const std::string_view partial = line.substr(begin, cursor - begin);
	completion.replace_begin = begin;
	completion.replace_end = line.size();

	std::vector<Scored> scored;
	for (const Pin& pin : m_pins) {
		if (const auto score = fuzzyScore(partial, pin.spec)) {
			scored.push_back({
			  {pin.spec, pin.spec, describe(pin).second, EntryKind::field},
        *score
			});
		}
	}
	if (!partial.empty()) {
		rank(scored);
	}
	for (auto& item : scored) {
		completion.entries.push_back(std::move(item.entry));
	}
	return completion;
}

void Model::setNodeRoot(std::function<Box<Node>()> root) {
	m_node_root = std::move(root);
	// node pins name nodes of the tree that just went away (editor Play stopping hands over an empty root);
	// param pins are global and stay
	std::erase_if(m_pins, [](const Pin& pin) { return not pin.parameter; });
}

void Model::applyQueued() {
	runQueuedNodeWork();
}

void Model::setAssetCheck(std::function<bool(std::string_view)> check) {
	m_asset_check = std::move(check);
}

}

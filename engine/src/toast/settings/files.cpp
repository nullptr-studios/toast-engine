/**
 * @file files.cpp
 * @ingroup api_settings
 */

#include "files.hpp"

#include "registry.hpp"
#include "text.hpp"

#include <charconv>
#include <fstream>
#include <sstream>
#include <toast/log.hpp>

namespace toast::params {
namespace _detail {

/**
 * @brief Returns the shortest double that prints like the float it came from
 *
 * An `f32` field of 0.1 widens to 0.10000000149011612, which is what TOML
 * would get. If the value round-trips through `f32`, we print the float's
 * shortest form and parse it back as a double, so the file says 0.1.
 * Values that really need double precision pass through unchanged.
 *
 * @param value  The number
 * @return The tidied number
 */
static auto tidy(f64 value) -> f64 {
	const auto narrowed = static_cast<f32>(value);
	if (static_cast<f64>(narrowed) != value) {
		return value;
	}
	std::array<char, 64> buffer {};
	const auto written = std::to_chars(buffer.data(), buffer.data() + buffer.size(), narrowed);
	f64 shortest = value;
	std::from_chars(buffer.data(), written.ptr, shortest);
	return shortest;
}

/**
 * @brief Converts one Scalar to its file form
 *
 * Vectors and quaternions become arrays of numbers (quaternions x y z w),
 * asset refs become their URI string.
 *
 * @param scalar  The value
 * @return The document node
 */
static auto scalarToJson(const Scalar& scalar) -> Document {
	return std::visit(
	    [](const auto& v) -> Document {
		    using T = std::decay_t<decltype(v)>;
		    if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, i64> || std::is_same_v<T, std::string>) {
			    return v;
		    } else if constexpr (std::is_same_v<T, f64>) {
			    return tidy(v);
		    } else if constexpr (std::is_same_v<T, glm::vec2>) {
			    return Document::array({tidy(v.x), tidy(v.y)});
		    } else if constexpr (std::is_same_v<T, glm::vec3>) {
			    return Document::array({tidy(v.x), tidy(v.y), tidy(v.z)});
		    } else if constexpr (std::is_same_v<T, glm::vec4> || std::is_same_v<T, glm::quat>) {
			    return Document::array({tidy(v.x), tidy(v.y), tidy(v.z), tidy(v.w)});
		    } else {
			    return v.uri;
		    }
	    },
	    scalar
	);
}

/// @brief Converts a Value to its file form
/// @param value Scalar or list
/// @return A node, or an array of nodes for a list
static auto valueToJson(const Value& value) -> Document {
	if (const auto* scalar = std::get_if<Scalar>(&value)) {
		return scalarToJson(*scalar);
	}
	auto array = Document::array();
	for (const auto& item : std::get<std::vector<Scalar>>(value)) {
		array.push_back(scalarToJson(item));
	}
	return array;
}

/**
 * @brief Reads an array of exactly @p count numbers
 * @param node   The node
 * @param count  2, 3 or 4
 * @return The numbers as floats, or nothing if the length or any element is wrong
 */
static auto jsonComponents(const Document& node, usize count) -> std::optional<std::array<f32, 4>> {
	if (!node.is_array() || node.size() != count) {
		return std::nullopt;
	}
	std::array<f32, 4> out {};
	for (usize i = 0; i < count; ++i) {
		if (!node[i].is_number()) {
			return std::nullopt;
		}
		out[i] = node[i].get<f32>();
	}
	return out;
}

/**
 * @brief Reads one file node as a Scalar of the given Type
 *
 * Strict about JSON types: an integer param refuses `1.5`, a bool refuses
 * `1`. A float param takes integers.
 *
 * @param node  The node
 * @param type  The param's Type
 * @return The value, or nothing if the node doesn't fit
 */
static auto jsonToScalar(const Document& node, Type type) -> std::optional<Scalar> {
	switch (type) {
		case Type::boolean: return node.is_boolean() ? std::optional<Scalar> {node.get<bool>()} : std::nullopt;
		case Type::integer: return node.is_number_integer() ? std::optional<Scalar> {node.get<i64>()} : std::nullopt;
		case Type::floating: return node.is_number() ? std::optional<Scalar> {node.get<f64>()} : std::nullopt;
		case Type::string: return node.is_string() ? std::optional<Scalar> {node.get<std::string>()} : std::nullopt;
		case Type::asset: return node.is_string() ? std::optional<Scalar> {AssetRef {node.get<std::string>()}} : std::nullopt;
		case Type::vec2: {
			const auto c = jsonComponents(node, 2);
			return c ? std::optional<Scalar> {glm::vec2 {(*c)[0], (*c)[1]}} : std::nullopt;
		}
		case Type::vec3: {
			const auto c = jsonComponents(node, 3);
			return c ? std::optional<Scalar> {glm::vec3 {(*c)[0], (*c)[1], (*c)[2]}} : std::nullopt;
		}
		case Type::vec4: {
			const auto c = jsonComponents(node, 4);
			return c ? std::optional<Scalar> {glm::vec4 {(*c)[0], (*c)[1], (*c)[2], (*c)[3]}} : std::nullopt;
		}
		case Type::quat: {
			const auto c = jsonComponents(node, 4);
			return c ? std::optional<Scalar> {glm::quat {(*c)[3], (*c)[0], (*c)[1], (*c)[2]}} : std::nullopt;
		}
	}
	return std::nullopt;
}

/**
 * @brief Reads a file node as a Value for a param
 * @param node      The node
 * @param type      The param's Type
 * @param is_array  True for list params, which need an array node
 * @return The value, or nothing if the node or any element doesn't fit
 */
static auto jsonToValue(const Document& node, Type type, bool is_array) -> std::optional<Value> {
	if (!is_array) {
		auto scalar = jsonToScalar(node, type);
		return scalar ? std::optional<Value> {Value {std::move(*scalar)}} : std::nullopt;
	}
	if (!node.is_array()) {
		return std::nullopt;
	}
	std::vector<Scalar> items;
	items.reserve(node.size());
	for (const auto& element : node) {
		auto scalar = jsonToScalar(element, type);
		if (!scalar) {
			return std::nullopt;
		}
		items.push_back(std::move(*scalar));
	}
	return Value {std::move(items)};
}

/// @brief Splits a dotted id into its keys
/// @param id E.g. `"hot_reload.enabled"`
/// @return E.g. `{"hot_reload", "enabled"}`
static auto splitId(std::string_view id) -> std::vector<std::string> {
	std::vector<std::string> parts;
	usize start = 0;
	while (true) {
		const usize dot = id.find('.', start);
		if (dot == std::string_view::npos) {
			parts.emplace_back(id.substr(start));
			return parts;
		}
		parts.emplace_back(id.substr(start, dot - start));
		start = dot + 1;
	}
}

/**
 * @brief Follows a dotted id through nested tables
 * @param document  The group document
 * @param id        Param id
 * @return The node, or null if any key on the way is missing or isn't a table
 */
static auto findNode(const Document& document, std::string_view id) -> const Document* {
	const Document* current = &document;
	for (const auto& part : splitId(id)) {
		if (!current->is_object()) {
			return nullptr;
		}
		const auto it = current->find(part);
		if (it == current->end()) {
			return nullptr;
		}
		current = &*it;
	}
	return current;
}

/**
 * @brief Writes a node at a dotted id, creating tables on the way
 *
 * A non-table in the way is replaced by a table, so `a = 1` followed by
 * setting `a.b` loses the 1. That can only happen if a param's id is a
 * prefix of another's.
 *
 * @param document  The group document
 * @param id        Param id
 * @param value     Node to store
 */
static void setNode(Document& document, std::string_view id, Document value) {
	Document* current = &document;
	const auto parts = splitId(id);
	for (usize i = 0; i + 1 < parts.size(); ++i) {
		Document& child = (*current)[parts[i]];
		if (!child.is_object()) {
			child = Document::object();
		}
		current = &child;
	}
	(*current)[parts.back()] = std::move(value);
}

/**
 * @brief Removes the node at a dotted id, and any tables left empty by that
 * @param document  The group document
 * @param id        Param id, missing keys are fine
 */
static void eraseNode(Document& document, std::string_view id) {
	// Walk down remembering each table, so we can prune on the way back up
	// After erasing the leaf, every ancestor that became empty is erased from its parent
	// The document root itself is never erased
	const auto parts = splitId(id);
	std::vector<Document*> chain {&document};
	for (usize i = 0; i + 1 < parts.size(); ++i) {
		Document* current = chain.back();
		const auto it = current->find(parts[i]);
		if (!current->is_object() || it == current->end() || !it->is_object()) {
			return;
		}
		chain.push_back(&*it);
	}
	chain.back()->erase(parts.back());
	for (usize i = chain.size() - 1; i > 0; --i) {
		if (!chain[i]->empty()) {
			break;
		}
		chain[i - 1]->erase(parts[i - 1]);
	}
}

}

using namespace _detail;

/**
 * @brief Decodes a BSON file into a ReadResult
 * @param bytes  File contents
 * @return ok with the document, or corrupt with the decoder's message if it fails or isn't an object
 */
static auto bsonToResult(const std::string& bytes) -> ReadResult {
	try {
		auto document = Document::from_bson(std::string_view {bytes});
		if (!document.is_object()) {
			return {ReadStatus::corrupt, Document::object(), "not a document"};
		}
		return {ReadStatus::ok, std::move(document), {}};
	} catch (const std::exception& error) { return {ReadStatus::corrupt, Document::object(), error.what()}; }
}

namespace _detail {

/// @brief Reads a whole file as bytes
/// @param path The file
/// @return Its contents; empty if it can't be opened
static auto readAll(const std::filesystem::path& path) -> std::string {
	std::ifstream in(path, std::ios::binary);
	std::stringstream buffer;
	buffer << in.rdbuf();
	return buffer.str();
}

}

DirectoryConfigSource::DirectoryConfigSource(std::filesystem::path directory, ConfigFormat format)
    : m_directory(std::move(directory)),
      m_format(format) { }

auto DirectoryConfigSource::pathFor(std::string_view group) const -> std::filesystem::path {
	return m_directory / (std::string {group} + (m_format == ConfigFormat::toml ? ".toml" : ".bson"));
}

auto DirectoryConfigSource::read(std::string_view group) const -> ReadResult {
	const auto path = pathFor(group);
	std::error_code ec;
	if (!std::filesystem::is_regular_file(path, ec)) {
		return {};
	}
	if (m_format == ConfigFormat::bson) {
		return bsonToResult(readAll(path));
	}
	auto parsed = tomlToDocument(readAll(path));
	if (!parsed) {
		return {ReadStatus::corrupt, Document::object(), parsed.error()};
	}
	return {ReadStatus::ok, std::move(*parsed), {}};
}

auto DirectoryConfigSource::write(std::string_view group, const Document& document) -> bool {
	const auto path = pathFor(group);
	std::error_code ec;
	std::filesystem::create_directories(m_directory, ec);

	// A file we couldn't parse is about to be replaced by only what the params know
	// Keep a copy so a hand edit with a typo isn't lost
	if (read(group).status == ReadStatus::corrupt) {
		auto backup = path;
		backup += ".bak";
		std::filesystem::copy_file(path, backup, std::filesystem::copy_options::overwrite_existing, ec);
		TOAST_WARN("Params", "{} could not be read; kept as {}", path.string(), backup.string());
	}

	// Write to a temporary next to the file and rename over it, so a crash
	// or full disk never leaves a half-written settings file behind
	auto temporary = path;
	temporary += ".tmp";
	{
		std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
		if (!out) {
			return false;
		}
		if (m_format == ConfigFormat::bson) {
			const auto bytes = Document::to_bson(document);
			out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		} else {
			out << documentToToml(document);
		}
		if (!out.good()) {
			return false;
		}
	}
	std::filesystem::rename(temporary, path, ec);
	return !ec;
}

Files::Files(std::unique_ptr<ConfigSource> project, std::unique_ptr<ConfigSource> saved)
    : m_project(std::move(project)),
      m_saved(std::move(saved)) { }

auto Files::source(Layer layer) const -> ConfigSource* {
	switch (layer) {
		case Layer::project: return m_project.get();
		case Layer::saved: return m_saved.get();
		default: return nullptr;
	}
}

void Files::load(GroupBase& group, bool keep_unsaved) {
	// Project first, then saved
	// Each layer is independent: its file is read, then every param's slot for that layer is set or cleared from it,
	// and setLayer() re-resolves the param each time
	// A missing key clears the slot, so deleting a line from the file and reloading really does bring the default back
	for (const Layer layer : {Layer::project, Layer::saved}) {
		ConfigSource* src = source(layer);
		if (src == nullptr || (keep_unsaved && group.dirty(layer))) {
			continue;
		}

		auto result = src->read(group.name());
		if (result.status == ReadStatus::corrupt) {
			TOAST_ERROR("Params", "'{}' could not be read ({}); using defaults for it", group.name(), result.error);
		}
		Document document =
		    result.status == ReadStatus::ok && result.document.is_object() ? std::move(result.document) : Document::object();

		for (ParamBase* param : group.params()) {
			if (layer == Layer::project && param->kind() == Kind::user) {
				continue;
			}
			const Document* node = findNode(document, param->id());
			if (node == nullptr) {
				if (param->layerValue(layer).has_value()) {
					param->setLayer(layer, std::nullopt);
				}
				continue;
			}
			// A bad value is warned about once per path per run, not on every reload, and then treated as if the key weren't there
			std::optional<Value> value;
			if (node->is_string() && param->type() == Type::integer && !param->isArray() && !param->options().empty()) {
				// an option written by its name
				if (auto parsed = fromText(node->get<std::string>(), Type::integer, false, param->options())) {
					value = std::move(*parsed);
				}
			} else {
				value = jsonToValue(*node, param->type(), param->isArray());
			}
			if (!value || !param->accepts(*value)) {
				if (m_reported.insert(std::string {group.name()} + "." + std::string {param->id()}).second) {
					TOAST_WARN(
					    "Params",
					    "'{}.{}' in the {} file is not a valid value; keeping the default",
					    group.name(),
					    param->id(),
					    layer == Layer::project ? "project" : "saved"
					);
				}
				param->setLayer(layer, std::nullopt);
				continue;
			}
			param->setLayer(layer, std::move(value));
		}

		// Keep the whole document, unknown keys included, as the base the next save() edits
		m_documents[{std::string {group.name()}, layer}] = std::move(document);
		group.clearDirty(layer);
	}
}

auto Files::save(GroupBase& group, Layer layer) -> bool {
	ConfigSource* src = source(layer);
	if (src == nullptr) {
		return false;
	}

	// Start from the document we last read or wrote, not from scratch, so keys for params that aren't live right now
	// (an extension that's off, a typo you're about to fix) survive the save
	const auto key = std::make_pair(std::string {group.name()}, layer);
	Document document = Document::object();
	if (const auto it = m_documents.find(key); it != m_documents.end()) {
		document = it->second;
	}

	for (ParamBase* param : group.params()) {
		const bool is_user = param->kind() == Kind::user;
		if (layer == Layer::project && is_user) {
			continue;
		}

		const auto& stored = param->layerValue(layer);
		const Document* existing = findNode(document, param->id());

		// "below" is what the param would be without this layer
		// The default for the project file, and the project value (or the default) for the saved file
		// Writing only values that differ from it keeps the files down to real overrides
		Document below = valueToJson(param->defaultValue());
		if (layer == Layer::saved && !is_user) {
			if (const auto& project_value = param->layerValue(Layer::project); project_value && param->accepts(*project_value)) {
				below = valueToJson(*project_value);
			}
		}

		// Three cases
		// - a good value that differs is written
		// - a good value equal to "below" removes the key
		// - a cleared layer removes the key, but only if the key there is one we can parse
		// An unparseable key is left alone so a broken hand edit stays visible in the file
		if (stored.has_value() && param->accepts(*stored)) {
			Document written = valueToJson(*stored);
			if (written != below) {
				setNode(document, param->id(), std::move(written));
			} else if (existing != nullptr) {
				eraseNode(document, param->id());
			}
		} else if (!stored.has_value() && existing != nullptr && jsonToValue(*existing, param->type(), param->isArray())) {
			eraseNode(document, param->id());
		}
	}

	if (!src->write(group.name(), document)) {
		TOAST_ERROR("Params", "Could not write the {} file of '{}'", layer == Layer::project ? "project" : "saved", group.name());
		return false;
	}
	m_documents[key] = std::move(document);
	group.clearDirty(layer);
	return true;
}

auto Files::saveDirty() -> usize {
	usize written = 0;
	for (const auto& entry : Registry::get().dirtyGroups()) {
		if (save(*entry.group, entry.layer)) {
			++written;
		}
	}
	return written;
}

auto Files::saveDirtyGroup(std::string_view name) -> size_t {
	size_t written = 0;
	for (const auto& entry : Registry::get().dirtyGroups()) {
		if (entry.group->name() == name && save(*entry.group, entry.layer)) {
			++written;
		}
	}
	return written;
}

void Files::reload() {
	(void)detail::takeFreshGroups();    // every live group is read below
	Registry::get().clearRuntime();
	for (GroupBase* group : Registry::get().groups()) {
		load(*group, true);
	}
}

auto Files::loadFresh() -> usize {
	const auto fresh = detail::takeFreshGroups();
	for (GroupBase* group : fresh) {
		load(*group, true);
	}
	return fresh.size();
}

}

/**
 * @file params_ffi.cpp
 *
 * The editor calls these from its own threads. Reads use
 * ParamBase::snapshot() or the newest pending value, so they never touch a
 * field the main thread is writing. Writes go through Registry::request()
 * and then wait up to 250 ms for the main thread to apply them, so the next
 * read sees the change.
 *
 * @ingroup api_settings
 * @see @ref arch_ffi
 */

#include "cook.hpp"
#include "registry.hpp"
#include "text.hpp"

#include <cctype>
#include <mutex>
#include <toast/ffi/settings.h>
#include <unordered_map>

namespace _detail {

using namespace toast::params;

/// Backing store for every `const char*` returned
static thread_local std::string g_string_return;
/// Message for toast_settings_last_error(), per thread
static thread_local std::string g_error;

/// How long a write waits for the main thread to apply it
constexpr auto k_write_wait = std::chrono::milliseconds(250);

/// Param holding the physics layer names
constexpr std::string_view k_layer_names = "physics.layers.names";
/// Param
constexpr std::string_view k_layer_abbreviations = "physics.layers.abbreviations";

/// Strings returned by toast_settings_get_desc(), kept alive for the process
struct Cached {
	std::string path;           ///< `<group>.<id>`
	std::string label;          ///< ParamBase::name()
	std::string category;       ///< First id segment, or the group name, title-cased
	std::string description;    ///< ParamBase::description()
};

/// Guards `g_cache`
static std::mutex g_cache_mutex;
/// Descriptor strings by path
/// Entries are never removed, so the pointers handed out stay valid
static std::unordered_map<std::string, Cached> g_cache;

/// @brief Turns `hot_reload` into `Hot reload`
/// @param text Identifier
/// @return Underscores as spaces, first letter upper-case
static auto titleCase(std::string text) -> std::string {
	for (char& c : text) {
		if (c == '_') {
			c = ' ';
		}
	}
	if (!text.empty()) {
		text.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(text.front())));
	}
	return text;
}

/// @brief Builds a param's full path
/// @param param A param with a group
/// @return `<group>.<id>`
static auto pathOf(const ParamBase& param) -> std::string {
	return std::string {param.group()->name()} + "." + std::string {param.id()};
}

/**
 * @brief Returns the cached descriptor strings for a param, making them on first use
 * @param param  The param
 * @return The entry, lives for the rest of the process
 * @threadsafe
 */
static auto cachedFor(const ParamBase& param) -> const Cached& {
	const std::lock_guard lock(g_cache_mutex);
	auto path = pathOf(param);
	auto it = g_cache.find(path);
	if (it != g_cache.end()) {
		return it->second;
	}
	const std::string_view id = param.id();
	const usize dot = id.rfind('.');
	Cached cached;
	cached.path = path;
	cached.label = param.name();
	cached.category = titleCase(std::string {dot == std::string_view::npos ? param.group()->name() : id.substr(0, id.find('.'))});
	cached.description = param.description();
	return g_cache.emplace(std::move(path), std::move(cached)).first->second;
}

/**
 * @brief Lists every param of every live group, in group construction order
 *
 * The C API addresses params by index into this list, so an index is only
 * meaningful until an extension loads or unloads a group.
 *
 * @return The params
 */
static auto allParams() -> std::vector<ParamBase*> {
	std::vector<ParamBase*> all;
	for (const GroupBase* group : Registry::get().groups()) {
		for (ParamBase* param : group->params()) {
			all.push_back(param);
		}
	}
	return all;
}

/// @brief Returns the param at an index of allParams()
/// @param index Index from the caller
/// @return The param, or null if out of range
static auto paramAt(i32 index) -> ParamBase* {
	if (index < 0) {
		return nullptr;
	}
	const auto all = allParams();
	return static_cast<usize>(index) < all.size() ? all[static_cast<usize>(index)] : nullptr;
}

/// @brief Maps a Type to the C enum, asset refs report as strings
/// @param type The Type
/// @return A `TOAST_SETTING_*` value
static auto ffiType(Type type) -> i32 {
	switch (type) {
		case Type::boolean: return TOAST_SETTING_BOOL;
		case Type::integer: return TOAST_SETTING_INT;
		case Type::floating: return TOAST_SETTING_FLOAT;
		case Type::string:
		case Type::asset: return TOAST_SETTING_STRING;
		case Type::vec2: return TOAST_SETTING_VEC2;
		case Type::vec3: return TOAST_SETTING_VEC3;
		case Type::vec4: return TOAST_SETTING_VEC4;
		case Type::quat: return TOAST_SETTING_QUAT;
	}
	return TOAST_SETTING_STRING;
}

/**
 * @brief Says whether the editor's generic row can show this param
 *
 * Lists, vectors and quaternions can't be drawn as one row yet, so they're
 * reported as hidden and only reachable through the text API.
 *
 * @param param  The param
 * @return True for plain bool, integer, float, string and asset params
 */
static auto drawableAsScalar(const ParamBase& param) -> bool {
	if (param.isArray()) {
		return false;
	}
	switch (param.type()) {
		case Type::vec2:
		case Type::vec3:
		case Type::vec4:
		case Type::quat: return false;
		default: return true;
	}
}

/// @brief Reads a numeric limit as a double
/// @param scalar The limit, if any
/// @return The number, or 0 when missing or not numeric
static auto toDouble(const std::optional<Scalar>& scalar) -> f64 {
	if (!scalar) {
		return 0.0;
	}
	if (const auto* d = std::get_if<f64>(&*scalar)) {
		return *d;
	}
	if (const auto* i = std::get_if<i64>(&*scalar)) {
		return static_cast<f64>(*i);
	}
	return 0.0;
}

/**
 * @brief Returns what a param will be once the queue is applied: the newest pending write, or its snapshot
 * @param path  `<group>.<id>`
 * @return The value, or nothing for an unknown path
 * @threadsafe
 */
static auto currentValue(const std::string& path) -> std::optional<Value> {
	auto& registry = Registry::get();
	const ParamBase* param = registry.find(path);
	if (param == nullptr) {
		return std::nullopt;
	}
	if (auto pending = registry.pendingValue(path)) {
		return pending;
	}
	return param->snapshot();
}

/**
 * @brief A pseudo key that addresses one element of the physics layer lists
 *
 * The editor's physics layer table edits names one row at a time, but the
 * params are two string lists. `physics.layers.3.name` maps to element 3 of
 * `physics.layers.names`. This is the one place the engine core knows about
 * an extension's params; it's a shortcut we haven't generalized.
 */
struct LayerKey {
	std::string_view array;    ///< #k_layer_names or #k_layer_abbreviations
	usize index;               ///< Element index
};

/**
 * @brief Recognizes `physics.layers.N.name` and `physics.layers.N.abbr`, where N is a row index
 * @param key  Any key
 * @return The array and index, or nothing for ordinary keys
 */
static auto parseLayerKey(std::string_view key) -> std::optional<LayerKey> {
	constexpr std::string_view k_prefix = "physics.layers.";
	if (!key.starts_with(k_prefix)) {
		return std::nullopt;
	}
	key.remove_prefix(k_prefix.size());
	const usize dot = key.find('.');
	if (dot == std::string_view::npos || dot == 0) {
		return std::nullopt;
	}
	usize index = 0;
	for (const char c : key.substr(0, dot)) {
		if (c < '0' || c > '9') {
			return std::nullopt;
		}
		index = (index * 10) + static_cast<size_t>(c - '0');
	}
	const std::string_view field = key.substr(dot + 1);
	if (field == "name") {
		return LayerKey {k_layer_names, index};
	}
	if (field == "abbr") {
		return LayerKey {k_layer_abbreviations, index};
	}
	return std::nullopt;
}

/// @brief Reads one physics layer name or abbreviation
/// @param key The element
/// @return The text, or empty if out of range
static auto layerElement(const LayerKey& key) -> std::string {
	const auto value = currentValue(std::string {key.array});
	if (!value) {
		return {};
	}
	const auto* items = std::get_if<std::vector<Scalar>>(&*value);
	if (items == nullptr || key.index >= items->size()) {
		return {};
	}
	const auto* text = std::get_if<std::string>(&(*items)[key.index]);
	return text != nullptr ? *text : std::string {};
}

/// @brief Picks the layer an editor write goes to
/// @param param The param
/// @return Layer::saved for Kind::user, else Registry::authoringLayer()
static auto authoringLayerFor(const ParamBase& param) -> Layer {
	return param.kind() == Kind::user ? Layer::saved : Registry::get().authoringLayer();
}

/// Waits up to `k_write_wait` for the main thread to apply the queue, gives up silently if the engine isn't ticking
static void settle() {
	Registry::get().waitForApply(k_write_wait);
}

/**
 * @brief Replaces, or resets to its default, one element of a physics layer list
 * @param key   The element
 * @param text  New text, or nothing to put the default element back
 */
static void writeLayerElement(const LayerKey& key, std::optional<std::string> text) {
	// Rebuild the whole list from the current value
	// Padded with defaults up to the default length so row N exists even if the saved list is shorter
	// Then write the list back as one value
	auto& registry = Registry::get();
	const ParamBase* param = registry.find(key.array);
	if (param == nullptr) {
		return;
	}
	std::vector<Scalar> items;
	if (const auto current = currentValue(std::string {key.array});
	    current && std::holds_alternative<std::vector<Scalar>>(*current)) {
		items = std::get<std::vector<Scalar>>(*current);
	}
	const auto defaults = std::get<std::vector<Scalar>>(param->defaultValue());
	if (items.size() < defaults.size()) {
		items.insert(items.end(), defaults.begin() + static_cast<isize>(items.size()), defaults.end());
	}
	if (key.index >= items.size()) {
		return;
	}
	items[key.index] = text ? Scalar {*text} : defaults[key.index];
	registry.request(std::string {key.array}, Value {std::move(items)}, authoringLayerFor(*param));
	settle();
}

/**
 * @brief Fits a typed C value to a scalar param, integers widen to floats, strings become asset refs
 * @param param  The param
 * @param input  What the caller passed
 * @return The value, or nothing for lists, vectors or a mismatched type
 */
static auto coerce(const ParamBase& param, Scalar input) -> std::optional<Value> {
	if (param.isArray()) {
		return std::nullopt;
	}
	switch (param.type()) {
		case Type::boolean:
			if (std::holds_alternative<bool>(input)) {
				return Value {std::move(input)};
			}
			break;
		case Type::integer:
			if (std::holds_alternative<i64>(input)) {
				return Value {std::move(input)};
			}
			break;
		case Type::floating:
			if (std::holds_alternative<f64>(input)) {
				return Value {std::move(input)};
			}
			if (const auto* integer = std::get_if<i64>(&input)) {
				return Value {Scalar {static_cast<f64>(*integer)}};
			}
			break;
		case Type::string:
			if (std::holds_alternative<std::string>(input)) {
				return Value {std::move(input)};
			}
			break;
		case Type::asset:
			if (const auto* text = std::get_if<std::string>(&input)) {
				return Value {Scalar {AssetRef {*text}}};
			}
			break;
		default: break;
	}
	return std::nullopt;
}

/**
 * @brief Shared body of the typed setters: check, queue for the authoring layer, wait
 * @param key    Full path; null is ignored
 * @param input  The value
 */
static void write(const char* key, Scalar input) {
	if (key == nullptr) {
		return;
	}
	auto& registry = Registry::get();
	ParamBase* param = registry.find(key);
	if (param == nullptr) {
		return;
	}
	auto value = coerce(*param, std::move(input));
	if (!value || !param->accepts(*value)) {
		return;
	}
	registry.request(key, std::move(*value), authoringLayerFor(*param));
	settle();
}

/// @brief Reads a scalar param's current value
/// @param key Full path; may be null
/// @return The scalar, or nothing for unknown keys and lists
static auto readScalar(const char* key) -> std::optional<Scalar> {
	if (key == nullptr) {
		return std::nullopt;
	}
	const auto value = currentValue(key);
	if (!value) {
		return std::nullopt;
	}
	if (const auto* scalar = std::get_if<Scalar>(&*value)) {
		return *scalar;
	}
	return std::nullopt;
}

}

using namespace ::_detail;

extern "C" {

auto toast_settings_count() noexcept -> i32 {
	return static_cast<i32>(allParams().size());
}

/**
 * @brief Fills @p out with the descriptor of the param at @p index, declared in toast/ffi/settings.h
 *
 * The strings point into a cache that lives for the process. `hidden` is
 * set for Kind::hidden params and for anything drawableAsScalar() refuses.
 * `step` is always 0; nothing sets it yet.
 *
 * @param index  0 to toast_settings_count() - 1
 * @param out    Descriptor to fill
 * @return 1 on success, 0 for a bad index or null @p out
 */
auto toast_settings_get_desc(i32 index, toast_setting_desc* out) noexcept -> i32 {
	const ParamBase* param = paramAt(index);
	if (param == nullptr || out == nullptr) {
		return 0;
	}
	const Cached& cached = cachedFor(*param);

	out->key = cached.path.c_str();
	out->label = cached.label.c_str();
	out->category = cached.category.c_str();
	out->description = cached.description.c_str();
	out->type = ffiType(param->type());
	out->min = toDouble(param->minValue());
	out->max = toDouble(param->maxValue());
	out->step = 0.0;
	out->option_count = static_cast<i32>(param->options().size());
	out->requires_restart = param->requiresRestart() ? 1 : 0;
	out->hidden = drawableAsScalar(*param) && param->kind() != Kind::hidden ? 0 : 1;
	out->kind = static_cast<i32>(param->kind());
	out->is_array = param->isArray() ? 1 : 0;
	out->value_type = static_cast<i32>(param->type());
	return 1;
}

/**
 * @brief Returns the asset type an asset-reference setting takes, declared in toast/ffi/settings.h
 * @param index  0 to toast_settings_count() - 1
 * @return The type name, or `""` for a bad index, a list, or a setting that isn't an asset reference
 */
auto toast_settings_get_asset_type(i32 index) noexcept -> const char* {
	const ParamBase* param = paramAt(index);
	if (param == nullptr || param->type() != Type::asset || param->isArray()) {
		return "";
	}
	return param->assetType().data() != nullptr ? param->assetType().data() : "";
}

/**
 * @brief Returns a setting's unit label, declared in toast/ffi/settings.h
 * @param index  0 to toast_settings_count() - 1
 * @return The unit, such as `"Hz"`, or `""` for a bad index or no unit
 */
auto toast_settings_get_unit(i32 index) noexcept -> const char* {
	const ParamBase* param = paramAt(index);
	return param != nullptr && param->unit().data() != nullptr ? param->unit().data() : "";
}

/**
 * @brief Returns one enum option name of a setting, declared in toast/ffi/settings.h
 * @param index   0 to toast_settings_count() - 1
 * @param option  0 to `option_count - 1`
 * @return The name, or null when either index is out of range
 */
auto toast_settings_get_option(i32 index, i32 option) noexcept -> const char* {
	const ParamBase* param = paramAt(index);
	if (param == nullptr || option < 0 || static_cast<usize>(option) >= param->options().size()) {
		return nullptr;
	}
	return param->options()[static_cast<usize>(option)].data();
}

auto toast_settings_get_bool(const char* key) noexcept -> i32 {
	const auto scalar = readScalar(key);
	const auto* typed = scalar ? std::get_if<bool>(&*scalar) : nullptr;
	return typed != nullptr && *typed ? 1 : 0;
}

auto toast_settings_get_int(const char* key) noexcept -> i64 {
	const auto scalar = readScalar(key);
	const auto* typed = scalar ? std::get_if<i64>(&*scalar) : nullptr;
	return typed != nullptr ? *typed : 0;
}

auto toast_settings_get_float(const char* key) noexcept -> f64 {
	const auto scalar = readScalar(key);
	if (!scalar) {
		return 0.0;
	}
	if (const auto* d = std::get_if<f64>(&*scalar)) {
		return *d;
	}
	if (const auto* i = std::get_if<i64>(&*scalar)) {
		return static_cast<f64>(*i);
	}
	return 0.0;
}

auto toast_settings_get_string(const char* key) noexcept -> const char* {
	g_string_return.clear();
	if (key != nullptr) {
		if (const auto layer_key = parseLayerKey(key)) {
			g_string_return = layerElement(*layer_key);
		} else if (const auto scalar = readScalar(key)) {
			if (const auto* text = std::get_if<std::string>(&*scalar)) {
				g_string_return = *text;
			} else if (const auto* asset = std::get_if<AssetRef>(&*scalar)) {
				g_string_return = asset->uri;
			}
		}
	}
	return g_string_return.c_str();
}

auto toast_settings_get_text(const char* key) noexcept -> const char* {
	g_string_return.clear();
	if (key != nullptr) {
		const ParamBase* param = Registry::get().find(key);
		if (const auto value = currentValue(key); param != nullptr && value) {
			g_string_return = toText(*value, param->type(), param->options());
		}
	}
	return g_string_return.c_str();
}

auto toast_settings_get_default_text(const char* key) noexcept -> const char* {
	g_string_return.clear();
	if (key != nullptr) {
		if (const ParamBase* param = Registry::get().find(key); param != nullptr) {
			g_string_return = toText(param->defaultValue(), param->type(), param->options());
		}
	}
	return g_string_return.c_str();
}

auto toast_settings_set_text(const char* key, const char* text) noexcept -> i32 {
	g_error.clear();
	if (key == nullptr || text == nullptr) {
		g_error = "no key or no text";
		return 0;
	}
	auto& registry = Registry::get();
	ParamBase* param = registry.find(key);
	if (param == nullptr) {
		g_error = std::string {"no parameter '"} + key + "'";
		return 0;
	}
	auto value = fromText(text, param->type(), param->isArray(), param->options());
	if (!value) {
		g_error = value.error();
		return 0;
	}
	if (!param->accepts(*value)) {
		g_error = "that is not a value it can take";
		return 0;
	}
	registry.request(key, std::move(*value), authoringLayerFor(*param));
	settle();
	return 1;
}

auto toast_settings_last_error() noexcept -> const char* {
	return g_error.c_str();
}

auto toast_settings_is_overridden(const char* key) noexcept -> i32 {
	if (key == nullptr) {
		return 0;
	}
	const ParamBase* param = Registry::get().find(key);
	if (param == nullptr) {
		return 0;
	}
	const auto current = currentValue(key);
	if (!current) {
		return 0;
	}
	return toText(*current, param->type(), param->options()) != toText(param->defaultValue(), param->type(), param->options()) ? 1
	                                                                                                                           : 0;
}

/**
 * @brief Writes a boolean setting to the authoring layer and waits briefly for it to apply, declared in toast/ffi/settings.h
 * @param key    Full path; unknown keys and values the param refuses are ignored
 * @param value  Nonzero for true
 */
void toast_settings_set_bool(const char* key, i32 value) noexcept {
	write(key, Scalar {value != 0});
}

/**
 * @brief Writes an integer setting to the authoring layer and waits briefly for it to apply, declared in toast/ffi/settings.h
 * @param key    Full path; unknown keys and values the param refuses are ignored
 * @param value  The new value; float settings take it too
 */
void toast_settings_set_int(const char* key, i64 value) noexcept {
	write(key, Scalar {value});
}

void toast_settings_set_float(const char* key, f64 value) noexcept {
	write(key, Scalar {value});
}

void toast_settings_set_string(const char* key, const char* value) noexcept {
	if (key == nullptr || value == nullptr) {
		return;
	}
	if (const auto layer_key = parseLayerKey(key)) {
		writeLayerElement(*layer_key, std::string {value});
		return;
	}
	write(key, Scalar {std::string {value}});
}

void toast_settings_reset(const char* key) noexcept {
	if (key == nullptr) {
		return;
	}
	if (const auto layer_key = parseLayerKey(key)) {
		writeLayerElement(*layer_key, std::nullopt);
		return;
	}
	auto& registry = Registry::get();
	if (const ParamBase* param = registry.find(key); param != nullptr) {
		registry.requestClear(key, authoringLayerFor(*param));
		settle();
	}
}

void toast_settings_reset_all() noexcept {
	auto& registry = Registry::get();
	for (const ParamBase* param : allParams()) {
		const Layer layer = authoringLayerFor(*param);
		if (param->layerValue(layer).has_value()) {
			registry.requestClear(pathOf(*param), layer);
		}
	}
	settle();
}

auto toast_settings_save() noexcept -> i32 {
	Registry::get().requestSave();
	return Registry::get().waitForApply(std::chrono::milliseconds(2000)) ? 1 : 0;
}

auto toast_settings_save_group(const char* group) noexcept -> int32_t {
	if (group == nullptr) {
		return 0;
	}
	Registry::get().requestSaveGroup(group);
	return Registry::get().waitForApply(std::chrono::milliseconds(2000)) ? 1 : 0;
}

auto toast_settings_is_dirty() noexcept -> int32_t {
	return Registry::get().dirtyGroups().empty() ? 0 : 1;
}

auto toast_settings_active_path() noexcept -> const char* {
	g_string_return = Registry::get().layerPath(Registry::get().authoringLayer());
	return g_string_return.c_str();
}

void toast_settings_restore() noexcept {
	Registry::get().requestRestore();
	Registry::get().waitForApply(std::chrono::milliseconds(2000));
}

auto toast_settings_cook(const char* config_dir, const char* toast_file, const char* stage_dir) noexcept -> i32 {
	if (config_dir == nullptr || toast_file == nullptr || stage_dir == nullptr) {
		return 0;
	}
	try {
		return cookConfigs(config_dir, toast_file, stage_dir) ? 1 : 0;
	} catch (...) { return 0; }
}
}

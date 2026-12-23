/**
 * @file settings.h
 * @author Xein
 * @date 27 Nov 2026
 * @brief C access to the settings registry, for the editor's settings windows
 *
 * Keys are `<group>.<param id>`, for example `time.fixed.rate`. Writes don't
 * apply at once: they're queued in the registry and applied at the start of
 * the next engine tick, and each setter waits up to 250 ms for that to
 * happen so a get right after a set usually sees the new value. User-kind
 * params write to the saved (per-user) layer, everything else to the layer
 * the registry is authoring (the project layer in the editor).
 *
 * Returned strings live in thread-local buffers and are valid until the next
 * string-returning call on the same thread. Implemented in
 * `settings/params_ffi.cpp`.
 *
 * @ingroup api_ffi
 * @see @ref manual_settings, @ref arch_ffi
 */

#pragma once
#include "export.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Value type of a setting as the C side sees it, asset references are reported as strings
enum toast_setting_type {
	TOAST_SETTING_BOOL = 0,      ///< Boolean
	TOAST_SETTING_INT = 1,       ///< 64-bit integer
	TOAST_SETTING_FLOAT = 2,     ///< Double
	TOAST_SETTING_STRING = 3,    ///< String, enum option or asset URI
	TOAST_SETTING_VEC2 = 4,      ///< Two floats; read and write it as text
	TOAST_SETTING_VEC3 = 5,      ///< Three floats; as text
	TOAST_SETTING_VEC4 = 6,      ///< Four floats; as text
	TOAST_SETTING_QUAT = 7,      ///< Quaternion; as text
};

/// Where a setting shows up in the editor, mirrors `params::Kind`
enum toast_setting_kind {
	TOAST_SETTING_KIND_NORMAL = 0,      ///< Always shown
	TOAST_SETTING_KIND_ADVANCED = 1,    ///< Behind the "advanced" toggle
	TOAST_SETTING_KIND_DEBUG = 2,       ///< Debug-only knobs
	TOAST_SETTING_KIND_USER = 3,        ///< Per-user preference, saved outside the project
};

/// Static description of one setting, filled by toast_settings_get_desc(), strings are owned by the engine
typedef struct {
	const char* key;             ///< Full key, `group.id`
	const char* label;           ///< Display name
	const char* category;        ///< Heading to file it under: the id's first segment or the group, title-cased
	const char* description;     ///< Tooltip text
	int32_t type;                ///< A toast_setting_type
	double min;                  ///< Lower bound, 0 when unbounded
	double max;                  ///< Upper bound, 0 when unbounded
	double step;                 ///< Always 0 for now
	int32_t option_count;        ///< Number of enum options; read them with toast_settings_get_option()
	int32_t requires_restart;    ///< 1 if a change only applies after a restart
	int32_t hidden;              ///< 1 for hidden params and for types that can't be drawn as one field
	int32_t kind;                ///< A toast_setting_kind (or the hidden kind's value)
	int32_t is_array;            ///< 1 for array params
	int32_t value_type;          ///< The engine's own `params::Type` value, finer than `type`
} toast_setting_desc;

/**
 * @brief Returns the number of registered settings
 * @return Count; indices for the other functions run from 0 to count - 1
 */
TOAST_C_API int32_t toast_settings_count(void) NOEXCEPT;

/**
 * @brief Fills @p out with the description of setting @p index
 * @param index  Setting index
 * @param out    Output struct
 * @return 1 on success, 0 for a bad index or null @p out
 */
TOAST_C_API int32_t toast_settings_get_desc(int32_t index, toast_setting_desc* out) NOEXCEPT;

/**
 * @brief Returns the asset type an asset-reference setting accepts
 * @param index  Setting index
 * @return Type name, or `""`
 */
TOAST_C_API const char* toast_settings_get_asset_type(int32_t index) NOEXCEPT;

/**
 * @brief Returns the unit label, such as `"Hz"` or `"s"`
 * @param index  Setting index
 * @return Unit, or `""`
 */
TOAST_C_API const char* toast_settings_get_unit(int32_t index) NOEXCEPT;

/**
 * @brief Returns one enum option of a setting
 * @param index   Setting index
 * @param option  0 to `option_count - 1`
 * @return The option text, or null when out of range
 */
TOAST_C_API const char* toast_settings_get_option(int32_t index, int32_t option) NOEXCEPT;

/**
 * @brief Reads a boolean setting
 * @param key  Setting key
 * @return 1 or 0; 0 for unknown keys
 */
TOAST_C_API int32_t toast_settings_get_bool(const char* key) NOEXCEPT;
/**
 * @brief Reads an integer setting
 * @param key  Setting key
 * @return The value; 0 for unknown keys
 */
TOAST_C_API int64_t toast_settings_get_int(const char* key) NOEXCEPT;
/**
 * @brief Reads a float setting, integers are converted
 * @param key  Setting key
 * @return The value; 0 for unknown keys
 */
TOAST_C_API double toast_settings_get_float(const char* key) NOEXCEPT;

/**
 * @brief Reads a string, enum or asset setting
 *
 * Also accepts the pseudo keys `physics.layers.<N>.name` and
 * `physics.layers.<N>.abbr`, which address one element of the physics
 * layer arrays.
 *
 * @param key  Setting key
 * @return The text (asset settings give their URI), or `""`
 */
TOAST_C_API const char* toast_settings_get_string(const char* key) NOEXCEPT;

/**
 * @brief Writes a boolean setting, ignored for unknown keys or values the param rejects
 * @param key    Setting key
 * @param value  Nonzero for true
 */
TOAST_C_API void toast_settings_set_bool(const char* key, int32_t value) NOEXCEPT;
/**
 * @brief Writes an integer setting, also works on float settings
 * @param key    Setting key
 * @param value  New value
 */
TOAST_C_API void toast_settings_set_int(const char* key, int64_t value) NOEXCEPT;
/**
 * @brief Writes a float setting
 * @param key    Setting key
 * @param value  New value
 */
TOAST_C_API void toast_settings_set_float(const char* key, double value) NOEXCEPT;
/**
 * @brief Writes a string, enum or asset setting, or one physics layer element (see toast_settings_get_string())
 * @param key    Setting key
 * @param value  New text
 */
TOAST_C_API void toast_settings_set_string(const char* key, const char* value) NOEXCEPT;

/**
 * @brief Clears the authored value so the setting falls back to the layer below (or its default)
 * @param key  Setting key
 */
TOAST_C_API void toast_settings_reset(const char* key) NOEXCEPT;
/// Clears every authored value, each in its own layer
TOAST_C_API void toast_settings_reset_all(void) NOEXCEPT;

/**
 * @brief Writes every dirty group to disk, waits up to 2 s
 * @return 1 if the save was applied in time
 */
TOAST_C_API int32_t toast_settings_save(void) NOEXCEPT;
/**
 * @brief Writes one group to disk, waits up to 2 s
 * @param group  Group name, such as `"time"`
 * @return 1 if applied in time, 0 on timeout or null @p group
 */
TOAST_C_API int32_t toast_settings_save_group(const char* group) NOEXCEPT;
/**
 * @brief Returns whether any group has unsaved changes
 * @return 1 when dirty
 */
TOAST_C_API int32_t toast_settings_is_dirty(void) NOEXCEPT;

/**
 * @brief Returns the folder of the layer that edits currently go to
 * @return Folder path
 */
TOAST_C_API const char* toast_settings_active_path(void) NOEXCEPT;

/**
 * @brief Returns a setting's current value as text, in the same format the config files use
 * @param key  Setting key
 * @return The text, or `""` for unknown keys
 */
TOAST_C_API const char* toast_settings_get_text(const char* key) NOEXCEPT;

/**
 * @brief Returns a setting's default value as text
 * @param key  Setting key
 * @return The text, or `""`
 */
TOAST_C_API const char* toast_settings_get_default_text(const char* key) NOEXCEPT;

/**
 * @brief Parses @p text and writes it to the setting, works for every type, vectors included
 * @param key   Setting key
 * @param text  Value text
 * @return 1 on success; 0 on failure, with the reason in toast_settings_last_error()
 */
TOAST_C_API int32_t toast_settings_set_text(const char* key, const char* text) NOEXCEPT;

/**
 * @brief Returns why the last toast_settings_set_text() on this thread failed
 * @return Error text, or `""`
 */
TOAST_C_API const char* toast_settings_last_error(void) NOEXCEPT;

/**
 * @brief Returns whether a setting differs from its default
 * @param key  Setting key
 * @return 1 when the current value's text differs from the default's
 */
TOAST_C_API int32_t toast_settings_is_overridden(const char* key) NOEXCEPT;

/// Throws away unsaved changes by reloading every layer from disk, waits up to 2 s
TOAST_C_API void toast_settings_restore(void) NOEXCEPT;

/**
 * @brief Bakes the project's config files into a packed game's staging folder
 * @param config_dir  The project's config folder
 * @param toast_file  The `.toast` project file
 * @param stage_dir   Output staging folder
 * @return 1 on success, 0 on failure or a null argument
 */
TOAST_C_API int32_t toast_settings_cook(const char* config_dir, const char* toast_file, const char* stage_dir) NOEXCEPT;

#ifdef __cplusplus
}
#endif

/**
 * @file prefab.hpp
 * @author Xein
 * @date 23 May 2026
 * @brief Prefab: the `.tnode` asset, a node tree flattened to chunks of reflected fields, in text and binary
 * @ingroup api_assets
 *
 * A `.tnode` file is any saved node tree: a scene, a level, a reusable enemy. The text format
 * (version 7) looks like this:
 * @code{.unparsed}
 * ~format @int = 7
 *
 * [Player type=game::Player]
 * m_uid @uid = aB3dE5fG7hJ
 * speed @float = 4.5
 * ~lua 0:jump_height = 2
 * died @signal = Kx9mN2pQ4rS "onPlayerDied"
 * .Movement
 *     acceleration @vec3 = 0 1 0
 *     ..Air
 *         air_spin @quat = 0 0 0 1
 *
 * [Sword type=toast::Node3D]
 * m_uid @uid = Kx9mN2pQ4rS
 * m_parent @uid = aB3dE5fG7hJ
 * m_source_prefab @uid = Zt5vW8yA1bC
 * ~override Qr7sT0uV3wX m_local_enabled @bool = false
 * @endcode
 *
 * Each `[name type=...]` header starts a chunk (one node); spaces in names are written as `_`.
 * Field lines are `name @type = value` with types `bool`, `int`, `float`, `double`, `string`, `uid`,
 * `vec2`, `vec3`, `vec4`, `quat` (written x y z w), each optionally prefixed `array_`. `.Group` and
 * `..Subgroup` lines mirror the reflection groups. A trailing `\` continues a line. The first chunk is
 * the root and is the only one without `m_parent`.
 *
 * A chunk with `m_source_prefab` is a reference to another prefab (a nested instance): it stores only
 * the fields that differ from that prefab's root, `~override` lines for changed fields of nodes inside
 * it, and none of its children.
 *
 * @see @ref manual_nodes, toast::INodeOwner::instantiate()
 */

#pragma once

#include <any>
#include <array>
#include <cstdint>
#include <iosfwd>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <toast/assets/core_types.hpp>
#include <toast/reflect/reflect.hpp>
#include <toast/types.hpp>
#include <unordered_set>
#include <vector>

namespace toast {
class Node;
}

namespace assets {

namespace _detail {
constexpr std::string_view array_str = "array_";       ///< Type prefix for array fields, e.g. `@array_float`
constexpr std::string_view bool_str = "bool";          ///< `@bool`
constexpr std::string_view int_str = "int";            ///< `@int` (stored as int; u32 values above INT_MAX keep their bits)
constexpr std::string_view float_str = "float";        ///< `@float`
constexpr std::string_view string_str = "string";      ///< `@string`, quoted with `\"` and `\\` escapes
constexpr std::string_view double_str = "double";      ///< `@double`
constexpr std::string_view uid_str = "uid";            ///< `@uid`, the 11-character UID text
constexpr std::string_view vec2_str = "vec2";          ///< `@vec2`, two space-separated floats
constexpr std::string_view vec3_str = "vec3";          ///< `@vec3`
constexpr std::string_view vec4_str = "vec4";          ///< `@vec4`
constexpr std::string_view quaternion_str = "quat";    ///< `@quat`, written x y z w

/// Current `.tnode` format version, written as `~format` in text and in the binary header; readers accept anything up to it
constexpr u16 format_version = 7;

/// First bytes of a binary `.tnode`, memcpy'd straight to and from the file (12 bytes with padding)
struct TOAST_API NodeFileBinaryHeader {
	const std::array<u8, 6> magic = {'T', 'N', 'O', 'D', 'E', '\0'};    ///< `TNODE\0`
	u16 version = format_version;                                       ///< Format version that wrote the file
	u32 node_count;                                                     ///< Number of node chunks that follow the global fields
};
}

/**
 * @brief A parsed `.tnode`: global fields plus one BasicNode chunk per node, root first
 *
 * A Prefab is data, not nodes. Turning it into a live tree is the node owner's job
 * (toast::INodeOwner::instantiate()), and turning a live tree back into one is the job of the
 * `Prefab(const toast::Node&, ...)` constructor. In between you can read and edit the chunks freely,
 * which is what the editor does for things like renaming the root.
 *
 * To spawn one at runtime you don't touch this class at all:
 * @code
 * void Spawner::fire() {
 *     Box<toast::Node> enemy = spawn("assets://enemies/grunt.tnode");    // toast::Node::spawn, child of this node
 * }
 * @endcode
 *
 * @see @ref manual_nodes
 */
class TOAST_API Prefab final : public Asset, public ISaveable {
public:
	/// What a snapshot of a live tree is for, which changes how nested instances and recursion are handled
	enum class Purpose : u8 {
		asset_definition,    ///< Saving the tree as its own `.tnode`, nodes that would make the file contain itself are dropped
		instance_copy,       ///< Copying a subtree to paste or duplicate; an instance root at the top is written as a reference
		editor_snapshot      ///< Undo and play-mode snapshots; keeps everything, recursion included
	};

	/**
	 * @brief Parses the text format
	 *
	 * Malformed lines are logged and skipped; the file still loads. Debug builds also run validate().
	 *
	 * @param file  Stream positioned at the start of a `.tnode` text file
	 */
	Prefab(std::istream& file);

	/**
	 * @brief Parses the binary format written by toBinary()
	 *
	 * A wrong magic or a newer version logs an error and leaves the prefab empty. Sections added in
	 * versions 3 to 7 are only read when the header says they're there. Truncated data reads as zeros
	 * rather than failing.
	 *
	 * @param bytes  The whole file
	 */
	Prefab(std::span<const u8> bytes);

	/**
	 * @brief Snapshots a live node tree
	 *
	 * Walks @p node and its children through reflection. Fields tagged `ReadOnly` or `NoSerialize`
	 * are skipped; node references become UIDs and are dropped (with a warning) if they point outside
	 * the tree; nested instances are written as references with only their overrides; Lua script
	 * variables are written as `~lua` lines when they differ from their default; editor-made signal
	 * connections are kept, code-made ones aren't.
	 *
	 * @param node      Root of the tree to save
	 * @param self_uid  UID of the `.tnode` being written, so references back to it can be cut, 0 if none
	 * @param purpose   What the snapshot is for
	 */
	explicit Prefab(const toast::Node& node, toast::UID self_uid = toast::UID(0), Purpose purpose = Purpose::asset_definition);

	Prefab() = default;
	/// @param other  Copied, chunks and purpose included
	Prefab(const Prefab& other);
	/// @param other  Moved from
	Prefab(Prefab&& other) noexcept;
	/// @param other  Copied
	/// @return This prefab
	auto operator=(const Prefab& other) -> Prefab&;
	/// @param other  Moved from
	/// @return This prefab
	auto operator=(Prefab&& other) noexcept -> Prefab&;

	/// @brief Returns `"node"`, the type id of `.tnode` files
	/// @return The type id
	[[nodiscard]]
	auto type() const -> std::string_view override {
		return "node";
	}

	/**
	 * @brief Returns toFile() for SaveMode::editor or toBinary() for SaveMode::game, after validate()
	 * @param mode  Output format
	 * @return File bytes
	 */
	auto serialize(SaveMode mode) const -> std::vector<u8> override;

	/// @brief Writes the text format, starting with `~format @int = 7`; long arrays and signal lists wrap at 90 columns
	/// @return The file text
	auto toFile() const -> std::string;

	/// @brief Writes the binary format the packaged game loads
	/// @return The file bytes
	auto toBinary() const -> std::vector<u8>;

	/**
	 * @brief Checks the structure: unique `m_uid`s and exactly one parentless chunk, at index 0
	 * @return True if fine, problems are logged as warnings but not fixed
	 */
	auto validate() const -> bool;

	/**
	 * @brief Formats a field value the way the text format writes it
	 *
	 * Strings in arrays are quoted; a single string isn't (writeField() quotes it).
	 *
	 * @param type      Field type
	 * @param is_array  Whether @p value holds a `std::vector` of the type
	 * @param value     The value as reflection stores it
	 * @return The text after `= `
	 */
	static auto stringifyValue(toast::FieldType type, bool is_array, const std::any& value) -> std::string;

	/**
	 * @brief Parses the text after `= ` into a value, the inverse of stringifyValue()
	 * @param type      Field type
	 * @param is_array  Whether to parse a space-separated list
	 * @param value     The text
	 * @return The value as reflection expects it, or nullopt if any token doesn't parse
	 */
	static auto valueFromString(toast::FieldType type, bool is_array, std::string_view value) -> std::optional<std::any>;

	/// One `name @type = value` line
	struct Field {
		std::string name;         ///< Reflected field name, e.g. `m_uid`
		toast::FieldType type;    ///< Element type
		bool is_array;            ///< True for `array_` types; #value then holds a `std::vector`
		std::any value;           ///< The value in the type reflection's getters and setters use

		/**
		 * @brief Returns the value as @p T, throws `std::bad_any_cast` on the wrong type
		 * @tparam T  Stored type
		 * @return The value
		 */
		template<typename T>
		[[nodiscard]]
		auto as() const -> T {
			return std::any_cast<T>(value);
		}
	};

	/// A `..Subgroup` inside a group
	struct Subgroup {
		std::string name;             ///< Subgroup name
		std::vector<Field> fields;    ///< Its fields

		/// @brief Finds a field by name
		/// @param field_name  Field name
		/// @return A copy of the field, or nullopt
		[[nodiscard]]
		auto find(std::string_view field_name) const -> std::optional<Field> {
			auto it = std::ranges::find_if(fields, [field_name](const auto& field) { return field.name == field_name; });
			if (it != fields.end()) {
				return *it;
			}
			return {};
		}
	};

	/// A `.Group` block of a chunk, matching a reflection group
	struct Group {
		std::string name;                   ///< Group name
		std::vector<Field> fields;          ///< Fields directly in the group
		std::vector<Subgroup> subgroups;    ///< Its subgroups

		/// @brief Finds a field in the group or any of its subgroups
		/// @param field_name  Field name
		/// @return A copy of the field, or nullopt
		[[nodiscard]]
		auto find(std::string_view field_name) const -> std::optional<Field> {
			auto it = std::ranges::find_if(fields, [&field_name](const auto& field) { return field.name == field_name; });
			if (it != fields.end()) {
				return *it;
			}
			for (const auto& g : subgroups) {
				auto g_it = g.find(field_name);
				if (g_it.has_value()) {
					return g_it;
				}
			}

			return {};
		}
	};

	/// A `~lua <instance>:<path> = <value>` line: a script variable the editor changed from its default
	struct LuaVarOverride {
		std::string path;     ///< `<script index>:<variable path>`, e.g. `0:jump_height`
		std::string value;    ///< The value as the Lua value codec writes it
	};

	/// One connection of a saved signal
	struct SignalConnection {
		toast::UID target;       ///< Node that receives the call; must be in the same file
		std::string function;    ///< Method or Lua function to call
		std::vector<signals::ParamBinding>
		    bindings;            ///< Argument bindings, encoded in text as a quoted `s<n>;` / `l<len>:<text>` string
	};

	/// A `<name> @signal = <target> "<function>" ["<bindings>"] ...` line
	struct Signal {
		std::string name;                             ///< Signal name on the source node
		std::vector<SignalConnection> connections;    ///< Connections made in the editor
	};

	/// Field overrides for one node inside a nested instance, from `~override <uid>[#n] <field line>`
	struct InteriorOverride {
		toast::UID target;            ///< UID of the node inside the instance
		u32 occurrence = 0;           ///< Which match to use when the same UID appears more than once (the same prefab nested twice)
		std::vector<Field> fields;    ///< Fields to set on it
	};

	/// One node chunk: a `[name type=...]` header and everything under it
	struct BasicNode {
		std::string name;    ///< Node name, underscores become spaces again when instantiated
		std::string
		    type;    ///< Reflected type, e.g. `toast::Node3D`, unknown types load as toast::Node and keep their chunk for saving

		std::vector<Field> fields;                 ///< Ungrouped fields, including `m_uid`, `m_parent` and `m_source_prefab`
		std::vector<Group> groups;                 ///< Grouped fields
		std::vector<LuaVarOverride> lua_vars;      ///< Script variable overrides
		std::vector<Signal> signals;               ///< Editor signal connections
		std::vector<InteriorOverride> interior;    ///< Overrides inside a nested instance; only on reference chunks

		/**
		 * @brief Finds a field anywhere in the chunk: ungrouped first, then groups and subgroups
		 * @param field_name  Field name
		 * @return A copy of the field, or nullopt
		 */
		[[nodiscard]]
		auto find(std::string_view field_name) const -> std::optional<Field> {
			auto it = std::ranges::find_if(fields, [&field_name](const auto& field) { return field.name == field_name; });
			if (it != fields.end()) {
				return *it;
			}
			for (const auto& g : groups) {
				auto g_it = g.find(field_name);
				if (g_it.has_value()) {
					return g_it;
				}
			}

			return {};
		}

		/// @brief Finds a `~lua` override by path
		/// @param path  `<index>:<variable>`
		/// @return Pointer into #lua_vars, or nullptr, invalidated when the vector changes
		[[nodiscard]]
		auto findLuaVar(std::string_view path) const -> const LuaVarOverride* {
			auto it = std::ranges::find_if(lua_vars, [&](const auto& v) { return v.path == path; });
			return it != lua_vars.end() ? &*it : nullptr;
		}
	};

	std::vector<Field>
	    global_fields;               ///< Lines before the first chunk, `~format` is stripped on load; nothing else uses these today
	std::vector<BasicNode> nodes;    ///< Chunks in file order; index 0 is the root

private:
	/// @brief Parses `name @type = value`, logs and returns nullopt on malformed lines
	/// @param line  Trimmed line
	/// @return The field or nullopt
	auto parseField(std::string_view line) -> std::optional<Field>;
	/// @brief Parses a `~lua <path> = <value>` line
	/// @param line  Line including the `~lua ` prefix
	/// @return The override or nullopt
	auto parseLuaVarOverride(std::string_view line) -> std::optional<LuaVarOverride>;
	/// @brief Parses a `<name> @signal = ...` line into its connections, zero targets are dropped with a warning
	/// @param line  The line
	/// @return The signal or nullopt
	auto parseSignal(std::string_view line) -> std::optional<Signal>;
	/// @brief Maps a type name like `array_vec3` to a FieldType
	/// @param type      Type text after `@`
	/// @param is_array  Set from the `array_` prefix
	/// @return The type, or nullopt if unknown
	auto parseType(std::string_view type, bool& is_array) -> std::optional<toast::FieldType>;
	/// @brief Forwards to valueFromString()
	/// @param type      Field type
	/// @param value     Text after `= `
	/// @param is_array  Whether to parse a list
	/// @return The value or nullopt
	auto parseValue(toast::FieldType type, std::string_view value, bool& is_array) -> std::optional<std::any>;

	/// @brief Parses one chunk: its header, fields, `~lua`, `~override`, signals and groups
	/// @param lines  From the `[...]` header up to the next one
	/// @return The chunk, or nullopt if the header is malformed
	auto parseNodeChunk(std::span<const std::string> lines) -> std::optional<BasicNode>;
	/// @brief Parses a `.Group` block and its subgroups
	/// @param lines  From the `.Group` line up to the next group or chunk
	/// @return The group
	auto parseGroupChunk(std::span<const std::string> lines) -> std::optional<Group>;
	/// @brief Parses a `..Subgroup` block
	/// @param lines  From the `..Subgroup` line up to the next subgroup
	/// @return The subgroup
	auto parseSubgroupChunk(std::span<const std::string> lines) -> std::optional<Subgroup>;

	/// @brief Appends the chunk for @p node and, unless it's a reference, recurses into its children
	/// @param node     Node to write
	/// @param is_root  True for the top of the snapshot; the root gets no `m_parent`
	void serializeNode(const toast::Node& node, bool is_root);

	/// @brief Writes a chunk in text form
	/// @param node  Chunk
	/// @param ss    Output
	void writeNode(const BasicNode& node, std::stringstream& ss) const;
	/// @brief Writes a `.Group` block, fields indented four spaces
	/// @param group  Group
	/// @param ss     Output
	void writeGroup(const Group& group, std::stringstream& ss) const;
	/// @brief Writes a `..Subgroup` block, fields indented eight spaces
	/// @param subgroup  Subgroup
	/// @param ss        Output
	void writeSubgroup(const Subgroup& subgroup, std::stringstream& ss) const;
	/**
	 * @brief Writes one field line; arrays longer than 90 columns are split one element per continuation line
	 * @param field   Field
	 * @param ss      Output
	 * @param offset  Indentation to prefix
	 */
	void writeField(const Field& field, std::stringstream& ss, std::string offset = "") const;
	/// @brief Writes a signal line wrapped at 90 columns, or nothing for a signal without connections
	/// @param signal  Signal
	/// @param ss      Output
	void writeSignal(const Signal& signal, std::stringstream& ss) const;
	/// @brief Returns the text type name, e.g. `array_float`
	/// @param type      Field type
	/// @param is_array  Adds the `array_` prefix
	/// @return Type text
	auto writeType(toast::FieldType type, bool is_array = false) const -> std::string;

	/**
	 * @brief Compares two field values of the same type; used to skip fields that match the base prefab
	 * @param type      Field type
	 * @param is_array  Whether both hold vectors
	 * @param a         First value
	 * @param b         Second value
	 * @return True if equal, exact float comparison; a type mismatch counts as different
	 */
	auto fieldEquals(toast::FieldType type, bool is_array, const std::any& a, const std::any& b) const -> bool;

	/**
	 * @brief Returns the root chunk of @p source with every field inherited along its `m_source_prefab` chain
	 *
	 * A prefab whose root is itself an instance of another prefab only stores overrides, so to know
	 * the effective base values we follow the chain upwards, adding fields and `~lua` overrides the
	 * nearer prefab doesn't set. Loads each parent prefab; stops on cycles or missing files.
	 *
	 * @param source  The referenced prefab
	 * @return The flattened root (grouped fields from parents are flattened into `fields`), or nullopt if @p source isn't loaded
	 */
	auto flattenedRootFields(const Handle<Prefab>& source) const -> std::optional<BasicNode>;

	/**
	 * @brief Returns the effective saved values of a node inside a nested instance
	 *
	 * Finds the nearest instance root above @p node, takes the chunk with the same `m_uid` from that
	 * instance's prefab, adds flattened root fields if @p node is itself an instance root, and applies
	 * every `~override` in that prefab targeting it.
	 *
	 * @param node  A node inside an instance
	 * @return The base chunk, or nullopt if the node isn't in the source prefab
	 */
	auto interiorBase(const toast::Node& node) const -> std::optional<BasicNode>;

	/**
	 * @brief Adds `~override` entries for every interior node of @p instance whose fields differ from interiorBase()
	 * @param instance  An instance root being written as a reference
	 * @param out       Its chunk; Prefab::BasicNode::interior is appended to
	 */
	void collectInteriorOverrides(const toast::Node& instance, BasicNode& out) const;

	toast::UID m_self_uid;                            ///< UID of the file being written, from the snapshot constructor
	Purpose m_purpose = Purpose::asset_definition;    ///< What the snapshot is for
	std::unordered_set<u64> m_allowed_uids;           ///< UIDs of nodes in this file; references to anything else are dropped
};

}

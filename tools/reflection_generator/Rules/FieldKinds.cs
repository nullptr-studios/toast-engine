/**
 * @file FieldKinds.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Maps a field's C++ type text to its FieldKind
 * @ingroup tool_reflect
 */

using ReflectionGenerator.Model;
using ReflectionGenerator.Parsing;

namespace ReflectionGenerator.Rules;

/**
 * @brief Field type classification
 * @ingroup tool_reflect
 */
internal static class FieldKinds
{
	/**
	 * @brief Picks the FieldKind for a type
	 *
	 * `std::vector<T>` is classified by T. Leading `toast::`, `std::` and
	 * `glm::` are ignored, so `glm::vec3` and `vec3` both work, but other
	 * qualifiers and aliases don't: `math::vec3` or a `using Color = vec3`
	 * fall through to Int. Unknown types still compile; the inspector just
	 * shows the wrong widget for them.
	 *
	 * @param typeName  Field type as written
	 * @return The kind; Int for anything unrecognized (enums included)
	 */
	public static FieldKind Infer(string typeName)
	{
		var trimmed = typeName.Trim();

		// classify a vector by its element or save throws bad_any_cast on std::vector<std::string>
		var element = trimmed.Contains("vector<")
			? TemplateArgs.Split(trimmed).FirstOrDefault() ?? ""
			: trimmed;

		var bare = element.Trim().TrimStartText("toast::").TrimStartText("std::").TrimStartText("glm::");

		if (element.Contains("Handle<")) return FieldKind.Uid;
		if (bare.StartsWith("Box<", StringComparison.Ordinal)) return FieldKind.Uid;

		return bare switch {
			"bool" => FieldKind.Bool,
			"int" or "int8_t" or "int16_t" or "int32_t" or "int64_t"
				or "uint8_t" or "uint16_t" or "uint32_t" or "uint64_t"
				or "i8" or "i16" or "i32" or "i64" or "u8" or "u16" or "u32" or "u64" or "isize" or "usize" => FieldKind.Int,
			"float" or "f32" => FieldKind.Float,
			"string" => FieldKind.String,
			"double" or "f64" => FieldKind.Double,
			"UID" => FieldKind.Uid,
			"vec2" => FieldKind.Vec2,
			"vec3" => FieldKind.Vec3,
			"vec4" => FieldKind.Vec4,
			"quat" or "quaternion" => FieldKind.Quaternion,
			// unknown types compile but the inspector widget will be wrong
			_ => FieldKind.Int,
		};
	}
}

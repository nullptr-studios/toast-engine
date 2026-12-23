/**
 * @file FieldKind.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief The value kinds a reflected field can have, mirroring `toast::FieldType`
 * @ingroup tool_reflect
 */

namespace ReflectionGenerator.Model;

/**
 * @brief How the engine stores and the inspector edits a reflected field
 *
 * Decided from the C++ type text by ReflectionGenerator.Rules.FieldKinds.Infer().
 * Arrays (`std::vector<T>`) take the kind of their element.
 *
 * @ingroup tool_reflect
 */
internal enum FieldKind
{
	Bool,
	Int,
	Float,
	String,
	Double,
	Uid,
	Vec2,
	Vec3,
	Vec4,
	Quaternion,
}

/**
 * @brief Maps FieldKind to the names the engine and the editor use
 * @ingroup tool_reflect
 */
internal static class FieldKindNames
{
	/**
	 * @brief Name of the matching `toast::FieldType` enumerator
	 *
	 * The same string is written as `field_type` in reflect.json, which the
	 * editor reads. Keep it in step with reflect_node.hpp.
	 *
	 * @param kind  Kind to name
	 * @return `bool_t`, `int_t`, `float_t`, `string_t`, `double_t`, `uid_t`, `vec2_t`, `vec3_t`, `vec4_t` or `quaternion_t`
	 */
	public static string Name(this FieldKind kind) => kind switch {
		FieldKind.Bool => "bool_t",
		FieldKind.Int => "int_t",
		FieldKind.Float => "float_t",
		FieldKind.String => "string_t",
		FieldKind.Double => "double_t",
		FieldKind.Uid => "uid_t",
		FieldKind.Vec2 => "vec2_t",
		FieldKind.Vec3 => "vec3_t",
		FieldKind.Vec4 => "vec4_t",
		FieldKind.Quaternion => "quaternion_t",
		_ => throw new ArgumentOutOfRangeException(nameof(kind)),
	};
}

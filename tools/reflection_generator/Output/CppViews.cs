/**
 * @file CppViews.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief Template models for the C++ templates, every decision about the generated code is made here
 * @ingroup tool_reflect
 */

using ReflectionGenerator.Analysis;
using ReflectionGenerator.Model;
using ReflectionGenerator.Rules;

namespace ReflectionGenerator.Output;

// templates only lay text out so every decision is made here

// Plain comments in record bodies: Doxygen folds doc comments here into the record's docs.

/**
 * @brief One reflected field as `node.generated.hpp.scriban` sees it
 *
 * The static `From(field, index)` builds it and picks the accessor class:
 * `AssetArrayFieldAccess` / `AssetFieldAccess` for `Handle<>` fields,
 * `EnumFieldAccess` for a non-array field with `Enum(...)`, plain
 * `FieldAccess` otherwise.
 *
 * @param Index           Position in the node's `_all_field_info` array
 * @param Name            C++ member name
 * @param TypeName        C++ type text
 * @param Kind            FieldKind name, e.g. `vec3`
 * @param IsArray         Whether it's a `std::vector`
 * @param Accessor        Engine accessor template used to read and write the field
 * @param AttributesInit  Attribute map initializer from CppText.Attributes()
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record FieldView(int Index, string Name, string TypeName, string Kind, bool IsArray, string Accessor, string AttributesInit)
{
	// Builds the view; index is the field's slot in the generated array.
	public static FieldView From(Field field, int index)
	{
		var isAsset = field.TypeName.Contains("Handle<");
		var isEnum = field.Attributes.Has("Enum") && !field.IsArray;
		var accessor = (isAsset, isEnum, field.IsArray) switch {
			(true, _, true) => "AssetArrayFieldAccess",
			(true, _, false) => "AssetFieldAccess",
			(false, true, _) => "EnumFieldAccess",
			_ => "FieldAccess",
		};
		return new FieldView(index, field.Name, field.TypeName, field.Kind.Name(), field.IsArray, accessor, CppText.Attributes(field.Attributes));
	}
}

/**
 * @brief A `Subgroup(...)` inside a group
 * @param Name    Display name
 * @param Slug    Lowercased name with spaces as `_`, used in C++ identifiers
 * @param Fields  Its fields
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record SubgroupView(string Name, string Slug, IReadOnlyList<FieldView> Fields);

/**
 * @brief A `Group(...)` of fields in the inspector
 * @param Name       Display name
 * @param Slug       Lowercased name with spaces as `_`; other punctuation passes through and breaks the C++, so keep group names to letters, digits and spaces
 * @param Fields     Fields directly in the group
 * @param Subgroups  Its subgroups
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record GroupView(string Name, string Slug, IReadOnlyList<FieldView> Fields, IReadOnlyList<SubgroupView> Subgroups);

/**
 * @brief A lifecycle method the node declares
 * @param Flag    `TickFunctionList` enumerator, e.g. `fixed_tick`
 * @param Method  C++ method name
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record TickFunctionView(string Flag, string Method);

/**
 * @brief A signal member
 * @param Name            Member name
 * @param TypeName        Full signal type
 * @param TypeIdsInit     `typeid` list of its arguments
 * @param AttributesInit  Attribute map initializer
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record SignalView(string Name, string TypeName, string TypeIdsInit, string AttributesInit);

/**
 * @brief One parameter of a reflected method, with the C++ that turns a `std::any` argument back into it
 *
 * Built by the static `From(parameter, index)`. With a default value, a
 * missing or empty argument falls back to the C++ default expression.
 *
 * @param Index         Position in the argument list
 * @param Name          Parameter name (may be empty)
 * @param Type          C++ type text
 * @param ArgName       Generated local name, `a0`, `a1`...
 * @param DefaultInit   Default value initializer from CppText.DefaultValue()
 * @param DynamicValue  Expression that produces the argument from `args`
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record ParameterView(int Index, string Name, string Type, string ArgName, string DefaultInit, string DynamicValue)
{
	// Builds the view and the conversion expression for argument `index`.
	public static ParameterView From(Parameter parameter, int index)
	{
		var cast = DynamicCast(parameter.Type, index);
		var value = parameter.Default is null
			? cast
			: $"((args.size() > {index} && args[{index}].has_value()) ? static_cast<std::decay_t<{parameter.Type}>>({cast}) : static_cast<std::decay_t<{parameter.Type}>>({parameter.Default}))";
		return new ParameterView(index, parameter.Name, parameter.Type, $"a{index}", CppText.DefaultValue(parameter.Default), value);
	}

	// arguments arrive from lua as std::any so every parameter kind needs its own way back to a c++ value
	// Box<T> arrives as Box<Node> and is narrowed with as<T>(), Handle<T>
	// arrives as a UID and is loaded through the asset manager, everything
	// else must be stored as exactly its decayed type (an int passed where
	// a float is expected throws std::bad_any_cast).
	private static string DynamicCast(string type, int index)
	{
		if (type.Contains("Box<")) {
			var node = type.Replace("toast::Box<", "").Replace("Box<", "").Replace("const ", "").Replace("&", "").Replace(">", "").Trim();
			return $"std::any_cast<toast::Box<toast::Node>>(args[{index}]).as<{node}>()";
		}
		if (type.Contains("Handle<")) {
			return $"assets::load<typename std::decay_t<{type}>::asset_type>(std::any_cast<toast::UID>(args[{index}]))";
		}
		return $"std::any_cast<std::decay_t<{type}>>(args[{index}])";
	}
}

/**
 * @brief A reflected method with the pieces its generated invoker needs
 *
 * Built by the static `From(method, qualifiedClassName)`.
 *
 * @param Name               Method name
 * @param ReturnType         C++ return type
 * @param ReturnsVoid        Whether the return type is exactly `void`
 * @param PointerType        Member function pointer type, e.g. `void (game::Spinner::*)(f32) const`
 * @param InvokerParameters  Extra typed parameters for the static invoker, each with a leading comma
 * @param ArgumentNames      `a0, a1, ...` to forward to the method
 * @param DynamicArguments   The ParameterView.DynamicValue expressions, comma-separated
 * @param AttributesInit     Attribute map initializer
 * @param Parameters         Parameter views
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record MethodView(
	string Name,
	string ReturnType,
	bool ReturnsVoid,
	string PointerType,
	string InvokerParameters,
	string ArgumentNames,
	string DynamicArguments,
	string AttributesInit,
	IReadOnlyList<ParameterView> Parameters)
{
	// Builds the view for a method of qualifiedClassName.
	public static MethodView From(Method method, string qualifiedClassName)
	{
		var parameters = method.Parameters.Select(ParameterView.From).ToList();
		var types = string.Join(", ", parameters.Select(p => p.Type));
		var constSuffix = method.IsConst ? " const" : "";

		return new MethodView(
			method.Name,
			method.ReturnType,
			method.ReturnType == "void",
			$"{method.ReturnType} ({qualifiedClassName}::*)({types}){constSuffix}",
			string.Concat(parameters.Select(p => $", std::decay_t<{p.Type}> {p.ArgName}")),
			string.Join(", ", parameters.Select(p => p.ArgName)),
			string.Join(", ", parameters.Select(p => p.DynamicValue)),
			CppText.Attributes(method.Attributes),
			parameters);
	}
}

/**
 * @brief Everything `node.generated.hpp.scriban` and the registry need about one node
 *
 * Built by the static `From(node, splitTypeInfo, moduleTypes)`.
 *
 * @param Name                 Class name
 * @param Slug                 Lowercased name; the generated file is `<Slug>.generated.hpp`
 * @param QualifiedName        `ns::Name`
 * @param ParentQualifiedName  Parent's qualified name; an unqualified parent is assumed to be in the node's namespace
 * @param ParentSlug           Parent's slug, to include its generated header
 * @param ParentExternal       True when the parent comes from another module and is linked by name at runtime
 * @param NamespaceName        Innermost namespace, or null
 * @param SourceFile           Header include path
 * @param IsInterface          `Interface` attribute: no factory
 * @param HasAssetHandle       Whether a field or method parameter uses `Handle<>`, to pull in the asset headers
 * @param SplitTypeInfo        Whether type info goes in its own `.cpp`
 * @param AllFields            Every field in array order
 * @param GlobalFields         Fields outside any group
 * @param Groups               Grouped fields
 * @param TickFunctions        Declared lifecycle methods
 * @param TickList             `TickFunctionList::a | TickFunctionList::b`, or `TickFunctionList::none`
 * @param Methods              Reflected methods
 * @param Signals              Signals
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record NodeView(
	string Name,
	string Slug,
	string QualifiedName,
	string? ParentQualifiedName,
	string? ParentSlug,
	bool ParentExternal,
	string? NamespaceName,
	string SourceFile,
	bool IsInterface,
	bool HasAssetHandle,
	bool SplitTypeInfo,
	IReadOnlyList<FieldView> AllFields,
	IReadOnlyList<FieldView> GlobalFields,
	IReadOnlyList<GroupView> Groups,
	IReadOnlyList<TickFunctionView> TickFunctions,
	string TickList,
	IReadOnlyList<MethodView> Methods,
	IReadOnlyList<SignalView> Signals)
{
	// Builds the view. moduleTypes holds the qualified names of every node in
	// this run, to tell local parents from ones in other modules.
	public static NodeView From(NodeType node, bool splitTypeInfo, ISet<string> moduleTypes)
	{
		var qualified = node.QualifiedName;
		var allFields = new List<FieldView>();

		// Add() hands out array indices in call order, so the order of the
		// calls below (global fields, then each group, then its subgroups)
		// is the layout of `_all_field_info`.
		FieldView Add(Field field)
		{
			var view = FieldView.From(field, allFields.Count);
			allFields.Add(view);
			return view;
		}

		// the order fields are added in is the index they get in the generated array
		var layout = FieldLayout.From(node.Fields);
		var global = layout.GlobalFields.Select(Add).ToList();
		var groups = layout.Groups.Select(group => new GroupView(
			group.Name,
			GroupSlug(group.Name),
			group.Fields.Select(Add).ToList(),
			group.Subgroups.Select(sub => new SubgroupView(sub.Name, GroupSlug(sub.Name), sub.Fields.Select(Add).ToList())).ToList()
		)).ToList();

		// Tick functions follow the table order, not declaration order.
		var tickFunctions = Rules.TickFunctions.All
			.Where(t => node.TickFunctions.Contains(t.Method))
			.Select(t => new TickFunctionView(t.Flag, t.Method))
			.ToList();

		var hasAssetHandle = node.Fields.Any(f => f.TypeName.Contains("Handle<"))
			|| node.Methods.Any(m => m.Parameters.Any(p => p.Type.Contains("Handle<")));

		return new NodeView(
			node.Name,
			node.Name.ToLowerInvariant(),
			qualified,
			node.Parent is { } parent ? Strings.Qualify(parent.Namespace ?? node.Namespace, parent.Name) : null,
			node.Parent?.Name.ToLowerInvariant(),
			// parent from another module is linked by name at runtime
			node.Parent is { } p && !moduleTypes.Contains(Strings.Qualify(p.Namespace ?? node.Namespace, p.Name)),
			node.Namespace,
			node.SourceFile,
			node.IsInterface,
			hasAssetHandle,
			splitTypeInfo,
			allFields,
			global,
			groups,
			tickFunctions,
			tickFunctions.Count == 0 ? "TickFunctionList::none" : string.Join(" | ", tickFunctions.Select(t => $"TickFunctionList::{t.Flag}")),
			node.Methods.Select(m => MethodView.From(m, qualified)).ToList(),
			node.Signals.Select(s => new SignalView(
				s.Name,
				s.TypeName,
				CppText.TypeIds(s.Arguments),
				CppText.Attributes(s.Attributes))).ToList());
	}

	// group names become part of c++ identifiers
	private static string GroupSlug(string name) => name.ToLowerInvariant().Replace(' ', '_');
}

/**
 * @brief One event field for the Lua event registration
 * @param Name      Field name
 * @param TypeName  C++ type text
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record EventFieldView(string Name, string TypeName);

/**
 * @brief An event to register with `scripting::registerLuaEvent`
 * @param Name           Event name
 * @param QualifiedName  `ns::Name`
 * @param SourceFile     Header to include
 * @param Sendable       Whether Lua may construct and send it
 * @param Fields         Its fields
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record EventView(string Name, string QualifiedName, string SourceFile, bool Sendable, IReadOnlyList<EventFieldView> Fields)
{
	// Builds the view from a parsed event.
	public static EventView From(EventType e) => new(
		e.Name,
		e.QualifiedName,
		e.SourceFile,
		e.Sendable,
		e.Fields.Select(f => new EventFieldView(f.Name, f.TypeName)).ToList());
}

/**
 * @brief One struct or import settings field
 * @param Name     Member name
 * @param Literal  The name as a C++ string literal
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record StructFieldView(string Name, string Literal);

/**
 * @brief A `[[ToastStruct]]` to register as a Lua value type
 * @param QualifiedName  C++ name
 * @param NameLiteral    Qualified name as a string literal (the Lua-visible name)
 * @param SourceFile     Header to include
 * @param Fields         Its fields
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record StructView(string QualifiedName, string NameLiteral, string SourceFile, IReadOnlyList<StructFieldView> Fields)
{
	// Builds the view from a parsed struct.
	public static StructView From(StructType s) => new(
		s.QualifiedName,
		Strings.Literal(s.QualifiedName),
		s.SourceFile,
		s.Fields.Select(f => new StructFieldView(f.Name, Strings.Literal(f.Name))).ToList());
}

/**
 * @brief An asset type to register with the asset manager
 * @param QualifiedName   C++ name
 * @param SourceFile      Header to include
 * @param TypeLiteral     Type id literal, e.g. `"note"`
 * @param CppLiteral      Qualified name literal
 * @param LuaLiteral      Lua name literal
 * @param Loader          `assets::Loader` enumerator
 * @param Reload          `assets::Reload` enumerator
 * @param HasLoad         Declares `load`
 * @param HasReload       Declares `reload`
 * @param HasCreate       Declares `create`
 * @param HasImport       Declares `import`
 * @param HasThumbnail    Declares `thumbnail`
 * @param SettingsFields  Fields of the nested `ImportSettings`, empty without one
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record AssetView(
	string QualifiedName,
	string SourceFile,
	string TypeLiteral,
	string CppLiteral,
	string LuaLiteral,
	string Loader,
	string Reload,
	bool HasLoad,
	bool HasReload,
	bool HasCreate,
	bool HasImport,
	bool HasThumbnail,
	IReadOnlyList<StructFieldView> SettingsFields)
{
	// Builds the view from a parsed asset type.
	public static AssetView From(AssetType a) => new(
		a.QualifiedName,
		a.SourceFile,
		Strings.Literal(a.TypeId),
		Strings.Literal(a.QualifiedName),
		Strings.Literal(a.LuaName),
		a.Loader,
		a.Reload,
		a.Members.Load,
		a.Members.Reload,
		a.Members.Create,
		a.Members.Import,
		a.Members.Thumbnail,
		a.ImportSettings?.Fields.Select(f => new StructFieldView(f.Name, Strings.Literal(f.Name))).ToList() ?? []);
}

/**
 * @brief Model for `reflect.generated.cpp`: everything the register function registers
 * @param Nodes          Nodes, parents first
 * @param Events         Supported events
 * @param Structs        Lua value structs
 * @param Assets         Asset types
 * @param Includes       Extra headers for structs and assets, sorted and unique
 * @param RegisterFn     Name of the generated function
 * @param SplitTypeInfo  Whether node type info lives in separate files
 * @param ApiMacro       Export macro for the explicit instantiations
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record RegistryView(
	IReadOnlyList<NodeView> Nodes,
	IReadOnlyList<EventView> Events,
	IReadOnlyList<StructView> Structs,
	IReadOnlyList<AssetView> Assets,
	IReadOnlyList<string> Includes,
	string RegisterFn,
	bool SplitTypeInfo,
	string ApiMacro);

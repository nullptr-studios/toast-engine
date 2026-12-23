/**
 * @file script_vars.cpp
 * @ingroup api_scripting
 */

#include "script_vars.hpp"

#include "script_runtime.hpp"

#include <toast/world/node.hpp>

namespace scripting {

auto scriptInstanceCount(const toast::Node& node) -> usize {
	auto* runtime = const_cast<toast::Node&>(node).scriptRuntime();
	return runtime == nullptr ? 0 : runtime->instanceCount();
}

auto scriptSchemaVersion(const toast::Node& node) -> u32 {
	auto* runtime = const_cast<toast::Node&>(node).scriptRuntime();
	return runtime == nullptr ? 0 : runtime->schemaVersion();
}

auto scriptInstanceSchema(const toast::Node& node, usize index) -> const ScriptSchema* {
	auto* runtime = const_cast<toast::Node&>(node).scriptRuntime();
	return runtime == nullptr ? nullptr : runtime->instanceSchema(index);
}

auto getScriptVar(const toast::Node& node, usize index, std::string_view path) -> std::any {
	auto* runtime = const_cast<toast::Node&>(node).scriptRuntime();
	return runtime == nullptr ? std::any {} : runtime->getVarByPath(index, path);
}

auto setScriptVar(toast::Node& node, usize index, std::string_view path, const std::any& value) -> bool {
	auto* runtime = node.scriptRuntime();
	return runtime != nullptr && runtime->setVarByPath(index, path, value);
}

auto scriptFunctions(const toast::Node& node) -> std::vector<LuaFunctionDesc> {
	auto* runtime = const_cast<toast::Node&>(node).scriptRuntime();
	return runtime == nullptr ? std::vector<LuaFunctionDesc> {} : runtime->functions();
}

auto scriptSignals(const toast::Node& node) -> std::vector<std::string> {
	auto* runtime = const_cast<toast::Node&>(node).scriptRuntime();
	return runtime == nullptr ? std::vector<std::string> {} : runtime->luaSignals();
}

auto scriptSignalArgTypes(const toast::Node& node, std::string_view signal) -> std::vector<std::string> {
	auto* runtime = const_cast<toast::Node&>(node).scriptRuntime();
	return runtime == nullptr ? std::vector<std::string> {} : runtime->luaSignalArgTypes(signal);
}

auto scriptSignalConnections(const toast::Node& node, std::string_view signal) -> std::vector<signals::ConnectionInfo> {
	auto* runtime = const_cast<toast::Node&>(node).scriptRuntime();
	return runtime == nullptr ? std::vector<signals::ConnectionInfo> {} : runtime->luaSignalConnections(signal);
}

auto connectScriptSignal(
    toast::Node& node, std::string_view signal, toast::Node& target, std::string_view function, bool forwards_args,
    const std::vector<signals::ParamBinding>& bindings
) -> bool {
	auto* runtime = node.scriptRuntime();
	return runtime != nullptr && runtime->connectLuaSignal(signal, target, function, forwards_args, bindings);
}

auto disconnectScriptSignal(toast::Node& node, std::string_view signal, toast::Node& target, std::string_view function) -> bool {
	auto* runtime = node.scriptRuntime();
	return runtime != nullptr && runtime->disconnectLuaSignal(signal, target, function);
}

void clearScriptSignal(toast::Node& node, std::string_view signal) {
	if (auto* runtime = node.scriptRuntime()) {
		runtime->clearLuaSignal(signal);
	}
}

}

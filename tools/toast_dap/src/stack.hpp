/**
 * @file stack.hpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief Puts the Lua frames of a frozen process where they belong in its C++ stack
 *
 * @ingroup api_tool_dap
 */

#pragma once

#include <memory>
#include <nlohmann/json.hpp>
#include <string_view>
#include <toast/scripting/debug/debug_layout.hpp>
#include <vector>

namespace toast_dap {

using scripting::debug::DebugBlock;
using scripting::debug::DebugCrossing;
using scripting::debug::DebugFrame;

struct MergedFrame {
	const nlohmann::json* native = nullptr;    ///< A StackFrame from lldb-dap
	const DebugFrame* lua = nullptr;           ///< A frame the engine recorded
};

/// @return Calls from Lua into C++ a thread is in, outermost first
auto crossingsOf(const DebugBlock& block, unsigned long long thread) -> std::vector<const DebugCrossing*>;

/**
 * @brief Cuts a function name down to its scopes and itself
 *
 * A PDB gives `void pong::Ball::serve(int)` and <tt>`static void __cdecl a::b(int)'::`2'::<lambda_1>::operator()</tt>.
 *
 * @param name  As the debugger shows it
 * @return `pong::Ball::serve`, <tt>a::b::`2'::<lambda_1>::operator()</tt>
 */
auto qualifiedName(std::string_view name) -> std::string;

/// @return Whether a C++ frame is only there to connect Lua and C++; only meaningful next to such a call
auto isGlue(const nlohmann::json& frame) -> bool;

/// @return Whether a C++ frame is the engine function that records calls from Lua
auto isEntry(const nlohmann::json& frame) -> bool;

/// @return Whether a thread is in the glue right under a call from Lua, where a C++ step ends when its function returns
auto returnedToGlue(const nlohmann::json& native) -> bool;

/**
 * @brief Merges both stacks and drops the glue between them
 * @param native     Frames from lldb-dap, innermost first; must outlive the result
 * @param crossings  From crossingsOf()
 * @return The stack to show, innermost first
 */
auto mergeStack(const nlohmann::json& native, const std::vector<const DebugCrossing*>& crossings) -> std::vector<MergedFrame>;

/**
 * @brief Checks and copies the block out of a readMemory answer
 * @param bytes  The whole block
 * @return The block, or null if this toast-dap doesn't know its layout
 */
auto readBlock(std::string_view bytes) -> std::unique_ptr<DebugBlock>;

/// @return Decoded base64; stops at the first character that isn't
auto decodeBase64(std::string_view text) -> std::string;
/// @return Standard base64
auto encodeBase64(std::string_view bytes) -> std::string;

}

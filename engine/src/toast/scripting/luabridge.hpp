/**
 * @file luabridge.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief One include for LuaBridge and the Lua C API, so every scripting file pulls them in the same way
 *
 * Extensions normally don't need this. Reach for toast/scripting/lua.hpp (toast::lua::Namespace and friends)
 * first, and include this only when you write raw `lua_State*` code or touch `luabridge::LuaRef` yourself.
 * @see https://github.com/kunitoki/LuaBridge3 for the LuaBridge docs.
 * @ingroup api_scripting
 */

#pragma once

#include <LuaBridge/LuaBridge.h>
#include <lua.hpp>

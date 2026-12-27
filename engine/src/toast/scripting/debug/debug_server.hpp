/**
 * @file debug_server.hpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief Serves the Lua debugger over the Debug Adapter Protocol, on localhost only
 * @ingroup api_scripting
 */

#pragma once

#include "lua_debugger.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <string_view>

struct lua_State;

namespace scripting::debug {

/**
 * @brief A DAP server for the scripts of this process
 *
 * One client at a time, which must send the token from the info file with `attach`. It can run any Lua
 * code here, so without the token it gets nothing. toast-dap is the intended client; sources
 * are chunk names (`assets://player.lua`), not files.
 *
 * Besides standard DAP it sends `toast/scriptReloaded {source}`, `toast/playStarted` and `toast/playStopped`.
 *
 * @threadsafe All members.
 */
class DebugServer {
public:
	/// What the server needs from the engine
	struct Host {
		/// Reads a script by chunk name
		SourceReader read;
		/// Calls a function with each interpreter and its index, while the calling thread owns it
		std::function<void(const std::function<void(lua_State*, usize)>&)> interpreters;
		/// Lists the folders behind `core://<name>/`
		std::function<std::vector<std::pair<std::string, std::filesystem::path>>()> mounts;
		/// Tells what a Lua value is to the engine
		LuaDebugger::Describe describe;
		/// Lists what a Lua value has besides its own fields
		LuaDebugger::Members members;
		/// Told when a debugger attached (true) or left (false), on the server's thread
		std::function<void(bool attached)> client_changed;
		/// A packaged game: the server only starts if #project is set
		bool packed = false;
		/// `id` of the project a development package was made from, empty for anything else
		std::string project;
	};

	/**
	 * @brief Starts listening and writes the info file clients connect with
	 * @param host       Access to the engine
	 * @param info_path  File to write: `{"version": 1, "pid", "port", "token"}` and Host::project if there's one,
	 *                   removed when the server stops
	 * @return The server, or null if it can't start
	 */
	static auto start(Host host, std::filesystem::path info_path) -> std::unique_ptr<DebugServer>;

	/// Ends the session, resumes every script and removes the info file
	~DebugServer();
	DebugServer(const DebugServer&) = delete;
	auto operator=(const DebugServer&) -> DebugServer& = delete;

	/// @return TCP port it listens on
	[[nodiscard]]
	auto port() const -> int;

	/// @return 0 no client, 1 attached, 2 it finished sending breakpoints
	[[nodiscard]]
	auto clientState() const -> int;

	/// @return true while a script is stopped
	[[nodiscard]]
	auto stopped() const -> bool;

	/// Resumes every script and lets them run without stopping until the next setPlaying()
	void resumeAll();

	/**
	 * @brief Tells the client a level started or stopped playing
	 * @param playing  Whether it started
	 */
	void setPlaying(bool playing);

	/**
	 * @brief Moves breakpoints to the new text of a script, call it before the script runs again
	 * @param source  Chunk name
	 */
	void scriptReloaded(std::string_view source);

private:
	struct Impl;
	/// @param impl  Server that is already listening, from start()
	explicit DebugServer(std::unique_ptr<Impl> impl);
	std::unique_ptr<Impl> m;
};

}

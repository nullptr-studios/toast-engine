/**
 * @file session.hpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief Joins the C++ debugger and the engine's Lua debugger into one session
 *
 * @ingroup api_tool_dap
 */

#pragma once

#include "channel.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>

namespace toast_dap {

struct Host {
	/// Calls a function later, on the session's thread
	std::function<void(std::chrono::milliseconds, std::function<void()>)> later;
	/// Starts the editor on a `.toast` file; throws std::runtime_error if it can't
	std::function<void(const std::filesystem::path& editor, const std::filesystem::path& manifest)> start_editor;
	/// Called once when the session is over and everything it had to say was sent
	std::function<void()> finished;
	/// Tells whether a process exists: one that was killed leaves its info file behind
	std::function<bool(std::int64_t pid)> running;
	/// Folder with the SDK's PDBs. A downloaded SDK isn't where its DLLs say it was built, so LLDB has to be told
	std::filesystem::path symbols;
	/// Folder where development packages of any project say how to connect, one file each
	std::filesystem::path games;
};

/**
 * @brief One debugging session
 *
 * Two debuggers look at the same process in different ways. lldb-dap stops all of it, and then nobody in it can
 * answer. The engine only parks the thread that runs the script, and answers from another. So at any time the
 * session is running, stopped in Lua (C++ still runs and lldb-dap can't inspect it) or stopped in C++ (the engine
 * is silent, and Lua frames are read from its memory, see debug_layout.hpp).
 *
 * Attach takes the player or packaged game of the project that started last, or else the editor that has it open.
 * Launch is for the editor.
 *
 * Attach arguments: `project` (folder or `.toast` file), `stopOnEngineErrors`. Launch adds `editor`.
 *
 * @code
 * Session session(client, native, lua, host);
 * io.run();    // the channels call back from here
 * @endcode
 */
class Session {
public:
	/**
	 * @param client  The IDE, already connected
	 * @param native  lldb-dap, opened on attach with `{}`
	 * @param lua     The engine's debug server, opened on attach with `{"port"}`
	 * @param host    The program
	 */
	Session(Channel& client, Channel& native, Channel& lua, Host host);
	~Session();
	Session(const Session&) = delete;
	auto operator=(const Session&) -> Session& = delete;

private:
	struct Impl;
	std::unique_ptr<Impl> m;
};

}

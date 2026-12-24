/**
 * @file toast_engine.cs
 * @author Xein
 * @date 10 Feb 2026
 * @brief C# wrapper over the engine's C API (`toast/ffi/engine.h`)
 * @ingroup player
 */

using System.Runtime.InteropServices;

namespace Toast.Player;

/**
 * @brief Owns the engine instance and exposes the C functions the player needs
 *
 * @code
 * using var engine = new ToastEngine();
 * engine.SetWorkingDirectory(project, artwork, cache, saved, core);
 * engine.SetRunMode(1);
 * engine.Init();
 * engine.CreateWindow("");
 * engine.StartGame();
 * while (!engine.ShouldClose()) engine.Tick();
 * engine.Shutdown();
 * @endcode
 *
 * @ingroup player
 * @mainthread Create, tick and dispose on the same thread
 */
internal sealed partial class ToastEngine : IDisposable
{
	private const string Engine = "toast_engine";
	private IntPtr m_handle;

	/**
	 * @brief Creates the engine
	 *
	 * Throws InvalidOperationException if the engine couldn't be created
	 */
	public ToastEngine()
	{
		m_handle = toast_create();
		if (m_handle == IntPtr.Zero) throw new InvalidOperationException("the engine could not be created");
	}

	/// Shuts down if needed and destroys the engine, safe to call twice
	public void Dispose()
	{
		if (m_handle != IntPtr.Zero)
		{
			toast_destroy(m_handle);
			m_handle = IntPtr.Zero;
		}
	}

	/**
	 * @brief Sets the project folders, call before Init()
	 * @param project  Project root
	 * @param artwork  Source art folder
	 * @param cache    Build and import cache
	 * @param saved    Per-user save folder; settings go in `<saved>/config`
	 * @param core     The engine's `core://` assets
	 */
	public void SetWorkingDirectory(string project, string artwork, string cache, string saved, string core) =>
		toast_set_working_directory(project, artwork, cache, saved, core);

	/**
	 * @brief Allows or forbids network access while resolving extensions, call before Init()
	 * @param allowed  True to allow; the player turns it off for packaged games
	 */
	public void SetNetwork(bool allowed) => toast_set_network(allowed ? 1 : 0);
	/**
	 * @brief Sets the run mode: 0 editor, 1 dev, 2 packed (anything else means editor)
	 * @param mode  The mode number
	 */
	public void SetRunMode(int mode) => toast_set_run_mode(mode);
	/**
	 * @brief Picks where assets load from
	 * @param gameMode  True for databases and paks, false for source files
	 */
	public void SetLoadMode(bool gameMode) => toast_set_load_mode(gameMode ? 1 : 0);
	/**
	 * @brief Opens a runtime asset database (`game.db`) and mounts the paks it lists
	 * @param path  Database file
	 * @return False if the database or one of its paks is missing
	 */
	public bool OpenAssetDatabase(string path) => toast_open_asset_database(path) != 0;
	/// Opens the project and starts every subsystem
	public void Init() => toast_init();
	/**
	 * @brief Opens the game window
	 * @param title  Window title; empty uses the project name
	 */
	public void CreateWindow(string title) => toast_create_window(title);
	/// Loads the start scene from the `gameplay.init_scene` setting
	public void StartGame() => toast_start_game();
	/// Runs one frame, the engine doesn't sleep; pacing is the caller's job
	public void Tick() => toast_tick();
	/**
	 * @brief Tells whether the window was closed or a close was requested
	 * @return True when the loop should stop
	 */
	public bool ShouldClose() => toast_should_close() != 0;
	/// The `project.max_tick_rate` setting (500 by default); 0 means uncapped
	public uint MaxTickRate => toast_max_tick_rate();
	/// Closes the project and unloads extensions, safe to call twice
	public void Shutdown() => toast_shutdown();
	/**
	 * @brief Renders an asset thumbnail
	 * @param type    Asset type name, e.g. `texture`
	 * @param source  Source file
	 * @param size    Edge length in pixels
	 * @return `size * size` RGBA8 pixels, or null if the type has no thumbnailer or it failed
	 */
	public byte[]? Thumbnail(string type, string source, uint size)
	{
		var rgba = new byte[size * size * 4];
		return toast_asset_thumbnail(type, source, "", size, rgba, (uint)rgba.Length) != 0 ? rgba : null;
	}

	/**
	 * @brief Rebuilds and hot-reloads every extension
	 * @return True on success
	 */
	public bool RecompileExtensions() => toast_extensions_recompile(IntPtr.Zero, 0) != 0;

	/// runs the importer of an asset type, returns the json result {ok, error, outputs}
	/**
	 * @brief Runs an asset type's importer on a source file
	 * @param type          Asset type name
	 * @param source        Source file
	 * @param destination   Output folder; created if missing
	 * @param settingsJson  Importer settings as a JSON object; empty means `{}`
	 * @return JSON `{ok, error, outputs: [{path, type, uid}]}`
	 */
	public string ImportAsset(string type, string source, string destination, string settingsJson) =>
		Marshal.PtrToStringUTF8(toast_asset_import(type, source, destination, settingsJson)) ?? "{}";

	// The native entry points; each mirrors the C function of the same name in engine.h.
	/// @return The engine handle, or zero
	[LibraryImport(Engine)] private static partial IntPtr toast_create();
	/// @param engine  Handle from toast_create()
	[LibraryImport(Engine)] private static partial void toast_destroy(IntPtr engine);
	/**
	 * @param project  Project root
	 * @param artwork  Source art folder
	 * @param cache    Cache folder
	 * @param saved    Save folder
	 * @param core     Core assets folder
	 */
	[LibraryImport(Engine, StringMarshalling = StringMarshalling.Utf8)]
	private static partial void toast_set_working_directory(string project, string artwork, string cache, string saved, string core);
	/// @param allowed  Nonzero to allow network access
	[LibraryImport(Engine)] private static partial void toast_set_network(int allowed);
	/// @param mode  0 editor, 1 dev, 2 packed
	[LibraryImport(Engine)] private static partial void toast_set_run_mode(int mode);
	/// @param mode  1 for game mode, anything else for editor mode
	[LibraryImport(Engine)] private static partial void toast_set_load_mode(int mode);
	/**
	 * @param path  Database file
	 * @return 1 on success
	 */
	[LibraryImport(Engine, StringMarshalling = StringMarshalling.Utf8)] private static partial int toast_open_asset_database(string path);
	/// Starts every subsystem
	[LibraryImport(Engine)] private static partial void toast_init();
	/// @param title  Window title
	[LibraryImport(Engine, StringMarshalling = StringMarshalling.Utf8)] private static partial void toast_create_window(string title);
	/// Loads the start scene
	[LibraryImport(Engine)] private static partial void toast_start_game();
	/// Runs one frame
	[LibraryImport(Engine)] private static partial void toast_tick();
	/// @return 1 once close was requested
	[LibraryImport(Engine)] private static partial int toast_should_close();
	/// @return Frame cap, 0 for uncapped
	[LibraryImport(Engine)] private static partial uint toast_max_tick_rate();
	/// Closes the project
	[LibraryImport(Engine)] private static partial void toast_shutdown();
	/**
	 * @param type      Asset type name
	 * @param source    Source file
	 * @param uid       Asset UID string, or empty
	 * @param size      Edge length in pixels
	 * @param rgba      Output buffer
	 * @param capacity  Buffer size in bytes
	 * @return 1 when filled
	 */
	[LibraryImport(Engine, StringMarshalling = StringMarshalling.Utf8)]
	private static partial int toast_asset_thumbnail(string type, string source, string uid, uint size, [Out] byte[] rgba, uint capacity);
	/**
	 * @param ids    Array of extension id strings, or zero
	 * @param count  Number of ids; 0 means all
	 * @return 1 on success
	 */
	[LibraryImport(Engine)] private static partial int toast_extensions_recompile(IntPtr ids, uint count);
	/**
	 * @param type          Asset type name
	 * @param source        Source file
	 * @param destination   Output folder
	 * @param settingsJson  Settings JSON
	 * @return Pointer to a UTF-8 JSON string in the engine's thread-local buffer; valid until the next call
	 */
	[LibraryImport(Engine, StringMarshalling = StringMarshalling.Utf8)]
	private static partial IntPtr toast_asset_import(string type, string source, string destination, string settingsJson);
}

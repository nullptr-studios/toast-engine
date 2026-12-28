/**
 * @file program.cs
 * @author Xein
 * @date 10 Feb 2026
 * @brief Entry point of the player
 * @ingroup player
 */

using System.Diagnostics;
using System.Runtime.InteropServices;

namespace Toast.Player;

/**
 * @brief Command line handling, boot sequence and frame pacing
 *
 * @code{.sh}
 * player                                    # run the packaged game next to the exe (game.db present)
 * player C:/games/mygame                    # run a project folder in development mode
 * player C:/games/mygame --editor-mode      # same, but with the editor run mode
 * player C:/games/mygame --scene assets://levels/yard.tnode   # start in a scene of your choice
 * player C:/games/mygame --title "Play yard"   # another title for the window
 * player C:/games/mygame --headless --frames 600   # no window, stop after 600 frames
 * player C:/games/mygame --reload-at 120    # recompile extensions at frame 120 (hot reload test)
 * player C:/games/mygame --thumbnail texture artwork/brick.png out.png 128
 * player C:/games/mygame --import mesh in.fbx out_dir '{"scale":1}'
 * @endcode
 *
 * @ingroup player
 * @see @ref manual_player
 */
internal static class Program
{
	/**
	 * @brief SDL's native error box, for failures a windowed exe can't print anywhere
	 * @param flags    `SDL_MESSAGEBOX_*` flags; 0x10 is error
	 * @param title    Window title
	 * @param message  Body text
	 * @param window   Parent window, or zero
	 * @return True if the box was shown
	 */
	[DllImport("SDL3", CallingConvention = CallingConvention.Cdecl)]
	[return: MarshalAs(UnmanagedType.U1)]
	private static extern bool SDL_ShowSimpleMessageBox(uint flags, [MarshalAs(UnmanagedType.LPUTF8Str)] string title,
		[MarshalAs(UnmanagedType.LPUTF8Str)] string message, IntPtr window);

	/**
	 * @brief Boots the engine for a project or packaged game and runs it
	 *
	 * A folder with `game.db` is a packaged game
	 * cache in `cache/`, no network, run mode 2 (packed), game load mode,
	 * and the database must * open
	 *
	 * Anything else is a project in development
	 * cache in `.toast/cache`, network on, run mode 1 (or 0 with `--editor-mode`)
	 *
	 *
	 * Both use `artwork/` and `saveData/` under the folder, and the core
	 * assets in `assets/` next to the exe
	 *
	 * @param args  Command line; see the class docs
	 * @return 0 on success, 1 if the game database is missing or a thumbnail failed
	 */
	public static int Main(string[] args)
	{
		// Parse the command line. Positional arguments are everything that
		// doesn't start with `--`, minus whatever follows `--import` and minus
		// the values of the options below
		var basePath = AppContext.BaseDirectory;
		var importAt = Array.IndexOf(args, "--import");
		string[] withValue = ["--frames", "--reload-at", "--scene", "--title"];
		var positional = args.Where((a, i) => !a.StartsWith("--", StringComparison.Ordinal)
			&& (importAt < 0 || i < importAt)
			&& (i == 0 || !withValue.Contains(args[i - 1]))).ToList();
		string Value(string option)
		{
			var at = Array.IndexOf(args, option);
			return at >= 0 && at + 1 < args.Length ? args[at + 1] : "";
		}
		var headless = args.Contains("--headless");
		_ = long.TryParse(Value("--frames"), out var frames);
		_ = long.TryParse(Value("--reload-at"), out var reloadAt);
		var scene = Value("--scene");
		// a shipped game always runs itself, stores add arguments of their own (Steam starts an accepted invite with
		// `+connect_lobby <id>`) and those aren't a project folder
		var shipped = File.Exists(Path.Combine(basePath, "game.db"));
		var project = positional.Count > 0 && !shipped ? Path.GetFullPath(positional[0]) : basePath;
		var packaged = File.Exists(Path.Combine(project, "game.db"));

		// Configure the engine before init
		// folders, network, run mode, and for a packaged game the runtime database
		using var engine = new ToastEngine();
		engine.SetWorkingDirectory(
			project: project,
			artwork: Path.Combine(project, "artwork"),
			cache: Directory.CreateDirectory(Path.Combine(project, packaged ? "cache" : ".toast/cache")).FullName,
			saved: Directory.CreateDirectory(Path.Combine(project, "saveData")).FullName,
			core: Path.Combine(basePath, "assets"));
		engine.SetNetwork(!packaged);
		engine.SetRunMode(packaged ? 2 : args.Contains("--editor-mode") ? 0 : 1);

		if (packaged)
		{
			engine.SetLoadMode(gameMode: true);
			var database = Path.Combine(project, "game.db");
			if (!engine.OpenAssetDatabase(database))
			{
				Fail($"Could not load the asset database of the game: {database} (or a pak it lists) is missing");
				return 1;
			}
		}

		// After init, the one-shot tools run and exit without a window
		// The editor calls these and reads the JSON line on stdout
		engine.Init();
		var thumbnailAt = Array.IndexOf(args, "--thumbnail");
		if (thumbnailAt >= 0 && thumbnailAt + 3 < args.Length)
		{
			var size = thumbnailAt + 4 < args.Length && uint.TryParse(args[thumbnailAt + 4], out var parsed) ? parsed : 256u;
			var rgba = engine.Thumbnail(args[thumbnailAt + 1], args[thumbnailAt + 2], size);
			if (rgba is not null) WritePng(args[thumbnailAt + 3], rgba, (int)size);
			Console.WriteLine(rgba is not null ? "{\"ok\":true}" : "{\"ok\":false}");
			engine.Shutdown();
			return rgba is not null ? 0 : 1;
		}
		if (importAt >= 0 && importAt + 3 < args.Length)
		{
			var json = importAt + 4 < args.Length ? args[importAt + 4] : "";
			Console.WriteLine(engine.ImportAsset(args[importAt + 1], args[importAt + 2], args[importAt + 3], json));
			engine.Shutdown();
			return 0;
		}
		// Normal run
		// Window (an empty title lets the engine use the one in the settings), start, loop, shut down
		if (!headless) engine.CreateWindow(packaged ? "" : Value("--title"));
#if TOAST_DEBUGGER
		if (packaged) DebugPackage(engine, project);
		// not debug.json: the editor may have the same project open
		else engine.StartDebugServer(Path.Combine(project, ".toast", "cache", "debug-player.json"));
#endif
		// a shipped game always starts at its own start scene
		if (scene.Length > 0 && !packaged) engine.StartScene(scene);
		else engine.StartGame();
		Run(engine, frames, reloadAt);
		engine.Shutdown();
		return 0;
	}

#if TOAST_DEBUGGER
	/**
	 * @brief Starts the debug server in a development package
	 *
	 * The editor writes `development.json` with the project's `id` next to the game when it builds one (F8). A
	 * release build has none, and a game without it can't be debugged.
	 *
	 * @param engine  Engine after Init()
	 * @param folder  Folder of the game
	 */
	private static void DebugPackage(ToastEngine engine, string folder)
	{
		var marker = Path.Combine(folder, "development.json");
		if (!File.Exists(marker)) return;
		try
		{
			using var json = System.Text.Json.JsonDocument.Parse(File.ReadAllText(marker));
			var project = json.RootElement.GetProperty("project").GetString();
			if (string.IsNullOrEmpty(project)) return;
			// the game doesn't know where its project is, toast-dap looks here too
			var data = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData, Environment.SpecialFolderOption.Create);
			engine.StartDebugServer(Path.Combine(data, "toast", "debug", $"{Environment.ProcessId}.json"), project);
		}
		catch (Exception e) when (e is System.Text.Json.JsonException or IOException or KeyNotFoundException or InvalidOperationException)
		{
			Console.Error.WriteLine($"This game can't be debugged, {marker} is broken: {e.Message}");
		}
	}
#endif

	/**
	 * @brief The main loop
	 *
	 * Pacing sleeps until about 1 ms before the next tick (only when more
	 * than 2 ms remain, since `Thread.Sleep` is coarse) and spins the rest
	 *
	 * A frame that runs late resets the schedule instead of bursting
	 *
	 * @param engine    Started engine
	 * @param frames    Stop after this many frames; 0 or less runs until closed
	 * @param reloadAt  Frame at which to recompile extensions; 0 never
	 * @mainthread
	 */
	private static void Run(ToastEngine engine, long frames, long reloadAt)
	{
		var stopwatch = Stopwatch.StartNew();
		var nextTick = stopwatch.Elapsed;
		for (var frame = 0L; !engine.ShouldClose() && (frames <= 0 || frame < frames); ++frame)
		{
			engine.Tick();
			if (reloadAt > 0 && frame == reloadAt) engine.RecompileExtensions();

			// Read the rate every frame so a setting changed at runtime applies at once
			// 0 means uncapped; the setting defaults to 500
			var maxRate = engine.MaxTickRate;
			if (maxRate == 0)
			{
				nextTick = stopwatch.Elapsed;
				continue;
			}
			nextTick += TimeSpan.FromSeconds(1.0 / maxRate);
			var remaining = nextTick - stopwatch.Elapsed;
			if (remaining > TimeSpan.Zero)
			{
				if (remaining > TimeSpan.FromMilliseconds(2)) Thread.Sleep(remaining - TimeSpan.FromMilliseconds(1));
				while (stopwatch.Elapsed < nextTick) Thread.SpinWait(50);
			}
			else
			{
				// fell behind, resync instead of bursting to catch up
				nextTick = stopwatch.Elapsed;
			}
		}
	}

	/**
	 * @brief CRC-32 (the zlib/PNG polynomial) of a buffer, bitwise and slow but fine for one thumbnail
	 * @param data  Bytes to hash
	 * @return The CRC as 4 big-endian bytes, ready for a PNG chunk
	 */
	private static byte[] Crc32(byte[] data)
	{
		var crc = 0xFFFFFFFFu;
		foreach (var b in data)
		{
			crc ^= b;
			for (var bit = 0; bit < 8; ++bit) crc = (crc & 1) != 0 ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
		}
		return BitConverter.GetBytes(~crc).Reverse().ToArray();
	}

	/**
	 * @brief Writes square RGBA8 pixels as a minimal PNG (IHDR, one IDAT, IEND)
	 * @param path  Output file
	 * @param rgba  `size * size * 4` bytes, rows top to bottom
	 * @param size  Width and height in pixels
	 */
	private static void WritePng(string path, byte[] rgba, int size)
	{
		// A PNG chunk is: big-endian length, type, data, CRC of type + data
		// Scanlines get a leading filter byte 0 (none) and the whole image is
		// one zlib stream. IHDR: width, height, 8-bit depth, color type 6
		// (RGBA), default compression, filter and no interlace
		static byte[] Chunk(string type, byte[] data)
		{
			var body = System.Text.Encoding.ASCII.GetBytes(type).Concat(data).ToArray();
			var crc = Crc32(body);
			var length = BitConverter.GetBytes((uint)data.Length).Reverse().ToArray();
			return length.Concat(body).Concat(crc).ToArray();
		}
		var raw = new byte[(size * 4 + 1) * size];
		for (var y = 0; y < size; ++y) Array.Copy(rgba, y * size * 4, raw, y * (size * 4 + 1) + 1, size * 4);
		using var compressed = new MemoryStream();
		using (var zlib = new System.IO.Compression.ZLibStream(compressed, System.IO.Compression.CompressionLevel.Optimal, true)) zlib.Write(raw);
		var header = BitConverter.GetBytes((uint)size).Reverse().Concat(BitConverter.GetBytes((uint)size).Reverse()).Concat(new byte[] { 8, 6, 0, 0, 0 }).ToArray();
		File.WriteAllBytes(path, new byte[] { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A }
			.Concat(Chunk("IHDR", header)).Concat(Chunk("IDAT", compressed.ToArray())).Concat(Chunk("IEND", [])).ToArray());
	}

	/**
	 * @brief Reports a fatal boot error on stderr and in an SDL message box
	 * @param message  What went wrong
	 */
	private static void Fail(string message)
	{
		Console.Error.WriteLine(message);
		// a windows exe has no console to show the line above
		try { SDL_ShowSimpleMessageBox(0x10 /* SDL_MESSAGEBOX_ERROR */, "Toast Engine", message, IntPtr.Zero); } catch (DllNotFoundException) { }
	}
}

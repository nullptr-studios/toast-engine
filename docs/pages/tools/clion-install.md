@page tools_clion_install Installing the CLion plugin

@tableofcontents

You download one zip and give it to CLion. After that, @ref tools_clion shows
what the plugin does.

## What you need

| What | Why |
|---|---|
| CLion 2026.3 or newer | Older versions don't load the plugin |
| Toast Editor with an SDK installed (@ref start_install) | The plugin talks to the editor, and takes the debugger from the SDK |
| [xmake](https://xmake.io) | Builds your C++, and tells CLion how |
| [LLVM](https://github.com/llvm/llvm-project/releases) 23 or newer | Only for breakpoints in C++. Lua works without it |

The debugger looks for the SDK in the running editor first and in the
`TOAST_SDK` environment variable after that. The editor sets it to the SDK you pick,
and CLion follows when you pick another one. You don't have to restart it.

## 1. Download the zip

Go to the plugin's [releases page](https://github.com/nullptr-studios/toast-clion/releases)
and download `toast-clion-<version>.zip` from the newest one. Don't extract it.

## 2. Install it from disk

1. In CLion, open **Settings** (Ctrl+Alt+S) and select **Plugins**.
2. Click the gear next to **Marketplace** and **Installed**, and choose
   **Install Plugin from Disk**.
3. Pick the zip.
4. The plugin needs two others, JetBrains' Lua and XMake for the build
   scripts. If you don't have them yet, CLion offers to install them. Accept.
5. Click **OK** and restart CLion.

If CLion doesn't offer them and says that a plugin is missing instead, search for
"Lua" (the one by JetBrains) and "XMake" under **Marketplace**, install both
and restart.

## 3. Open your game

1. Choose **File > Open** and pick your game's `.toast` file. An extension's
   folder works too.
2. CLion asks whether you trust the project. It has to, because building runs the
   project's scripts.
3. When a message asks **Load the C++ code?**, click **Load C++ Code**. xmake
   writes a `compile_commands.json`, and CLion reads the game's code from it. Until
   then it underlines almost everything in your C++ files.

You can do the last step again from the menu of the toast in the toolbar.

## 4. Check that it works

Open the same project in Toast Editor. The dot on the toast at the top of CLion's window
turns green within a few seconds, and Play next to it lights up. If it stays
red, look at @ref tools_clion_problems.

## Updating and removing it

To update, download the new zip and install it the same way. CLion replaces the
old version and keeps your settings.

To remove it, open **Settings > Plugins > Installed**, right-click **Toast
Engine** and choose **Uninstall**. Your project keeps working without it: the plugin
only leaves CLion's own settings in the `.idea` folder.

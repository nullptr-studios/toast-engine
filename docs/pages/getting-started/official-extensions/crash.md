@page start_ext_crash Toast Crash: getting started

@tableofcontents

When a game crashes on your machine you attach a debugger. When it crashes on
somebody else's, you usually get "it closed". This extension gets you more than
that: the reason and a stack trace in the log and, on Windows, a window where
that person can copy the report or save a dump for you.

## Add the extension

1. Open **Toast Engine > Extensions**.
2. Paste `https://github.com/nullptr-studios/toast-crash` into the bar at the top and
   press the add button.
3. Wait for the card to finish building. On Windows this also builds the reporter
   window, a small .NET program, so the .NET SDK has to be installed.

@image html ext_crash_add.svg "The bar at the top of the Extensions page: the address (1) and the add button (2)"

There's nothing to set up. The log says it's ready:

```
crash handlers installed (reporter ready), dumps go to C:\my-game\.toast\cache\crashes
```

On Linux the same line says `logs only`, because there's no window there.

## Crash on purpose

Try it once now, so you know it works before you need it. Put this in a
C++ node or in your game's extension, somewhere you can trigger it:

```cpp
#include <crash/crash.hpp>

crash::triggerTestCrash(crash::TestCrash::access_violation);
```

Run it **without a debugger attached**. With one, the extension stands aside so
the debugger gets the crash.

@image html memory_crash_reporter.svg "The reporter window after a test crash: the reason (1), the frame that failed (2), your own code (3), where the dump went (4) and the buttons (5)"

The game stays frozen while the window is open. Nothing is written to disk until
somebody asks for it:

| Button | What it does |
|---|---|
| **Copy** | Puts the reason and the stack on the clipboard, ready to paste into a bug |
| **Save full dump** | Writes a `.dmp` for Visual Studio or WinDbg, and the report as a `.txt` next to it |
| **Open folder** | Shows the dump in Explorer. Appears once there is one |
| **Close** | Lets the game die |

## Ship it with your game

A build copies the reporter next to your game, so players get the same window. To
have crashes only reach the log, turn off **Open reporter** in the project's settings
(`crash.open_reporter`) and restart.

@image html ext_crash_settings.svg "The Toast Crash page of the settings"

A dump holds all of the game's memory. That makes it big, and it can contain
whatever the player typed, so ask before you collect them.

## If the window doesn't open

| Look at | Because |
|---|---|
| A debugger is attached | The crash goes to the debugger |
| The log says `crash_reporter was not found next to the extension library` | The reporter didn't build. Rebuild the extension and read its output |
| The log says `Toast Crash is disabled` | `crash.enabled` is off, or `TOAST_CRASH_HANDLER` is 0 |
| You're on Linux | There's no window. The reason is in the log |

@ref manual_ext_crash has every setting, what the handler hooks into, and the five kinds
of test crash.

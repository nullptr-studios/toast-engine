@page editor_manual_logs Logs

@tableofcontents

The Logs panel is the second tab of the drawer (hold Space, or Ctrl+Space to pin
it). Everything the engine, your extensions, your Lua scripts and the editor
itself log ends up here, from the first line of engine startup onwards. It's also
open from **Tools > Logs**.

@image html editor_logs_panel.svg "The Logs panel in the Pong project: the severity toggles with their counts (1), lock auto-scroll, clear and timestamps (2), the search box (3), Filter (4) and the warning markers on the scrollbar (5)"

## Where the lines come from

The editor doesn't read logs straight from the engine. The engine starts a small
program, the log server, and sends every line to it. The server keeps the
history, and the Logs panel connects to it as a viewer. That's how you still see
the lines that were logged before the main window existed, and why other viewers
can watch the same session.

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10, style=rounded];
  engine [label="Engine + extensions\n+ Lua + editor"];
  server [label="log_server\n(keeps the history)"];
  panel [label="Logs panel"];
  other [label="Other viewers"];
  engine -> server [label="port 12800"];
  server -> panel [label="127.0.0.1:12801\nhistory first, then live"];
  server -> other [style=dashed];
}
@enddot

The server and its options are in @ref tools_log_server. How to log from C++ and
what a sink is are in @ref manual_logging.

\note The panel connects once. If the log server dies, the panel stops updating
until you restart the editor. New lines are still written by the engine; you just
can't see them here.

## Reading a line

Each row shows the severity, the sink (the subsystem that logged it, like
`Engine`, `Assets`, `Editor` or your extension's name), the message, and the
`file:line` it came from. Turn on "Show precise timestamps" to add the time with
milliseconds.

Long messages are cut to `editor.logs.max_message_length` characters (500 by
default, set it between 80 and 5000 on the Editor page of Project Settings). The
full text is always in the detail window.

**Double-click** a row (or right-click > Open) for the detail window, "Log Entry":
timestamp, file, the whole message, extra details and, for errors that have one,
a backtrace. Its buttons copy the backtrace, the message, or everything.

@image html editor_logs_detail.svg "The Log Entry window for a warning, opened by double-clicking its row. Copy backtrace (1) copies only the frames"

Right-click a row for **Open**, **Copy** (the whole entry as one CSV line) and
**Copy message**.

## Filtering

There are three filters, and a line shows only when it passes all of them.

**Severity toggles.** ERROR, WARN, INFO and TRACE across the top, each with a
count badge (it stops at "999+"). TRACE starts off, because extensions use it for
the chatty stuff. Critical lines count as ERROR.

**Per-sink filters.** "Filter" opens a list of every sink that has logged so far.
Each sink has its own WARN, INFO and TRACE toggles, plus one tri-state box that
flips all three ("Toggle Warning/Info/Trace for this sink"). ERROR is always on per
sink: you can silence a noisy system, but not its errors. "Reset" turns
everything back on.

@image html editor_logs_filter.svg "The Filter flyout: ERROR is always on (1), Reset turns everything back on (2), and Events has INFO and TRACE switched off (3)"

**Search.** Type in "Search..." and every word must appear somewhere in the line:
the severity, sink, file name, message or details. It's case-insensitive and
waits a quarter of a second after you stop typing. `assets error rock` finds
errors from the Assets sink mentioning rock.

Toggle states and sink filters are saved per project in `.toast/logs/filters.json`.

## The rest of the toolbar

| Button | Does |
|---|---|
| Auto-scroll to latest | Keeps the newest line in view while it is on; turn it off to read without the list moving |
| Clear logs | Empties the panel (the log server keeps its own copy) |
| Show precise timestamps | Adds a timestamp column |

The scrollbar has orange and red marks where warnings and errors are, so you can
jump to the one error in ten thousand lines without searching.

\warning The panel keeps every line of the session in memory and never trims
them. A long session with TRACE logging from a busy system makes the editor grow,
and every filter change scans everything. Press **Clear logs** now and then if you
leave the editor open for days.

\hood
Lines arrive on a network thread as protobuf `LogBatch` frames (a 4-byte
big-endian length, then the message) and are queued; the panel applies a whole
burst in one UI pass. UDP 12802 is used for discovery between servers and
viewers. The client is `app/Logs/Logger.cs`, the panel `LogsViewModel`.
\endhood

Next: @ref editor_manual_git.

@page tools_log_server The log server

@tableofcontents

The engine doesn't write its own log file, and it doesn't talk to the editor's
Logs panel directly. Every `TOAST_INFO` and friends goes over TCP to a separate
process, `log_server`, which keeps the history, writes it to a CSV file and
forwards it to anyone watching. The reason is crashes. A log file written by the
process that just died loses its last lines, which are the ones you wanted. A
separate process still has them. It sees the connection drop and writes
"connection lost" at the end.

The source is in `tools/log_server`. The logging API itself is on
@ref manual_logging, and the editor's panel on @ref editor_manual_logs.

## How it gets started

You don't start it. When the engine's logger starts, it looks for
`log_server.exe` (`log_server` on Linux) next to `toast_engine.dll`, then next
to the running executable. It starts the server detached, with no window. The
editor copies (or symlinks) the SDK's `log_server` next to itself at startup
for the same reason.

The engine spawns a server even if one is already running. On Windows the new
one fails to bind and exits, and the engine talks to whichever process owns the port. It
tries to connect 10 times, one second apart. If that never works, the logger
gives up for the rest of the run and every record is dropped. So if logs never
appear anywhere, check that `log_server` is actually in the SDK.

Here's everything that talks to the server, and on which port:

@dot
digraph {
  rankdir=LR;
  node [shape=box, fontname=Helvetica, fontsize=10, style=rounded];
  edge [fontname=Helvetica, fontsize=9];
  engine [label="toast_engine\nLogger"];
  server [label="log_server\none asio thread", style="rounded,bold"];
  editor [label="editor Logs panel\n(any viewer)"];
  csv [label="logs/YYYY-MM-DD_HH-MM-SS.csv", shape=note];
  up [label="log_server --upload\n(detached copy)"];
  kenzo [label="kenzo.nullptr.es:8080", shape=cylinder];
  finder [label="anything on the LAN"];
  engine -> server [label="TCP 12800\nLogBatch frames"];
  server -> editor [label="TCP 12801\nhistory, then live"];
  finder -> server [label="UDP 12802\ntoast-log?", dir=both];
  server -> csv [label="append per batch"];
  server -> up [label="session over"];
  csv -> up [style=dashed];
  up -> kenzo [label="HTTP"];
}
@enddot

## The three ports

| Port | Protocol | Who connects |
|---|---|---|
| 12800 | TCP | The engine. Fixed in the engine (`Logger::port`); `--port` only changes the server's side. |
| 12801 | TCP | Viewers, such as the editor's Logs panel. Fixed on both sides. |
| 12802 | UDP | Discovery. A datagram of exactly `toast-log?` gets the reply `toast-log/1 12801 <hostname>`. |

Both TCP ports speak the same framing: a 4-byte big-endian length, then a
serialized `LogBatch` from `protos/logging.proto`. Each `LogData` record has the
fields you'd expect (timestamp, severity, file, line, sink, message, details,
backtrace), with severities running from `TRACE` up to `CRITICAL`. A zero-length frame from the
engine means goodbye.

A frame on the wire, for a batch whose serialized `LogBatch` is 300 bytes:

```
00 00 01 2c   <300 bytes of protobuf: LogBatch { repeated LogData logs = 1; }>
```

The engine never sends a frame over 4 MiB (`Logger::k_max_frame_bytes`); a
burst goes out as several. The server accepts up to 64 MiB before it decides
the stream is broken.

A viewer that connects gets the whole history first, in frames of up to about
4 MiB, then every new record as its own frame. There's no gap and no duplicate
between the two: the snapshot and the subscription happen in one step
on the server's single thread. If you want to write your own viewer (a
terminal UI, a web page), that's the whole protocol: connect to 12801 and read
frames.

## One engine run, start to finish

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant E as engine (Logger)
  participant S as log_server
  participant F as session .csv
  participant V as viewer (editor)
  E->>S: spawn detached (log_server.exe next to toast_engine.dll)
  loop up to 10 attempts, 1 s apart
    E->>S: connect 127.0.0.1:12800
  end
  Note over E: records queue up until the connection is made,<br/>or are dropped for good after attempt 10
  S->>F: create, first row "Saving logs to PATH"
  V->>S: connect :12801
  S->>V: history, frames of up to about 4 MiB
  loop every batch
    E->>S: u32 length (big-endian) + LogBatch
    S->>F: append rows
    S->>V: one frame per record
  end
  alt clean exit
    E->>S: 00 00 00 00 (goodbye)
    S->>F: INFO "Toast Engine exited cleanly"
  else crash or kill
    E--xS: socket closes
    S->>F: CRITICAL "Toast Engine connection lost (probable crash or kill)"
  end
  S->>V: the tail, up to 500 ms
  S->>F: close
  S->>S: spawn "log_server --upload ..." unless KENZO_NO_UPLOAD=1
  Note over S: exits now, unless --infinite
</pre>\endhtmlonly

## Sessions

A session starts when an engine connects and ends when the last one leaves.
Usually there's only one. When you press F6 in the editor there are two, the
editor and the game, and both write to the same session. That's why you see
the game's messages in the Logs panel. For every session the server:

1. creates a new CSV file and logs `Saving logs to <path>` as its first row
2. appends every batch to the file as it arrives, so a crash of the *server*
   still leaves everything written so far
3. when an engine leaves, adds a row for it: INFO `Toast Engine exited cleanly`
   after a goodbye frame, or CRITICAL
   `Toast Engine connection lost (probable crash or kill)` after a plain
   disconnect
4. after the last engine, gives viewers up to 500 ms to receive the tail, then
   closes the file

Without `--infinite`, the process exits right after the first session. A frame
longer than 64 MiB is treated as a corrupt stream and drops that engine. A frame
that doesn't decode as a `LogBatch` adds a warning row and the session carries
on.

The CSV columns are
`Timestamp,Severity,Filepath,Line,Sink,Message,Details,Backtrace`, and the file
is named after the session start, `YYYY-MM-DD_HH-MM-SS.csv` (with `-1`, `-2`...
if that name is taken). It goes into the first of these folders that works:

1. `%APPDATA%/nullptr-studios/toast-engine/logs` on Windows,
   `$XDG_DATA_HOME/nullptr-studios/toast-engine/logs` (or
   `~/.local/share/...`) elsewhere
2. `./logs` in the server's working directory
3. `<temp>/nullptr-studios/toast-engine/logs`

## Sessions are uploaded

When a session ends, the server starts a detached copy of itself that gzips
the CSV and uploads it to our log collector, `http://kenzo.nullptr.es:8080`, along
with the machine's host name, your user name, the start time, the duration and
the size. It's how we get logs from playtests without asking for them. If you
don't want that, and outside the team you probably don't, set:

```powershell
$env:KENZO_NO_UPLOAD = "1"
```

The value has to be exactly `1`. Empty sessions (a zero-byte CSV) are never
uploaded either. The upload itself is two HTTP requests, made with libcurl by
the detached copy:

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant S as log_server (session over)
  participant U as log_server --upload CSV --host --user --started --duration --size
  participant K as kenzo.nullptr.es:8080
  S->>U: spawn detached, then carry on or exit
  U->>U: gzip CSV into CSV.gz.tmp
  U->>K: GET /kenzo/token
  K-->>U: 200 {"token": "..."}
  U->>K: POST /api/collections/logs/records<br/>Authorization: Bearer TOKEN<br/>multipart: host, user, started, duration_s, size, file
  K-->>U: 2xx
  U->>U: delete the .gz.tmp, exit
  Note over U,K: any failure along the way: give up silently, the CSV stays where it was
</pre>\endhtmlonly

| Form field | Value |
|---|---|
| `host` | The machine's host name |
| `user` | Your OS user name |
| `started` | Session start, UTC |
| `duration_s` | Session length in seconds |
| `size` | The CSV's size in bytes, before gzip |
| `file` | `<csv stem>.csv.gz`, `application/gzip` |

The CSV on your disk is never deleted by any of this. Only the temporary
`.gz.tmp` is. `KENZO_REMOTE_URL` points the upload somewhere
else instead (the checks use it for a local fake server). The uploader gives up
quietly on any failure: a 10 s connect timeout, 30 s for the token request, 300
s for the upload, or a stall below 1 KiB/s for 60 s. It never delays the game or
the editor, since it runs in its own process after the session is closed.

## Running it by hand

```
log_server                 # listen on 12800, exit after the first engine leaves
log_server --infinite      # keep serving engine after engine
log_server --port 13000    # a different engine port, for testing the server itself
```

`--port=13000` works too. A bad argument prints `error: <message>` and the
usage, and exits with 2. If the engine port is taken, it prints
`Error: <reason>` and exits with 1.

On Windows the server is built as a GUI-subsystem program so it never opens a
console when the engine spawns it. The side effect is that you won't see its
status lines when you run it from a terminal either. Read the CSV.

Ctrl+C or a system shutdown on Windows, and SIGINT, SIGTERM or SIGHUP
elsewhere: each one closes the session file before the process exits, then
starts the upload. So does an unhandled exception.

\hood
Everything runs as coroutines on one asio `io_context` thread (engine
listener, viewer listener, discovery). The history and the subscriber
list need no locks for that reason; only the session file has a mutex, because
the shutdown hooks can reach it from another thread. `finishSession` is
single-shot, so a signal arriving during a normal shutdown doesn't close the
file twice.

The in-memory history is never trimmed. With `--infinite` over a long day it
only grows, and every new viewer gets all of it. Each viewer also has an
unbounded send queue. On Windows the listener sockets don't use
`SO_REUSEADDR`, which is what makes a second server fail to bind instead of
sharing the port. The detached uploader is relaunched through
`/proc/self/exe` on POSIX, which exists on Linux but not on macOS.
\endhood

## Where to start reading the code

| To understand | Open |
|---|---|
| Argument parsing, the three listeners, shutdown hooks | `tools/log_server/src/main.cpp` |
| Framing, sessions, viewers, discovery | `tools/log_server/src/server.cpp` |
| The CSV, the history, subscriptions, `finishSession` | `tools/log_server/src/storage.cpp` |
| Gzip, the token, the multipart POST, the detached launch | `tools/log_server/src/upload.cpp` |
| The upload URL and `KENZO_REMOTE_URL` | `tools/log_server/src/remote_config.hpp` |
| The engine side: spawning, retries, the queue, goodbye | `engine/src/toast/logger.cpp` |
| The message types | `protos/logging.proto` |

## Testing the server

`log_server_checks` is a second binary built from the same sources with a small
check runner instead of `main`. It covers closing a session (including from two
threads at once), the gzip step and the whole upload path against a fake HTTP
server on 127.0.0.1, with `APPDATA` pointed at a temporary folder so it doesn't
touch your real logs:

```powershell
xmake build log_server_checks
xmake run log_server_checks
```

`tools/log_server/test.lua` is older than the framing: it sends one unframed
record to port 8080, which the current server doesn't listen on. Don't use it.

Next: @ref tools_imhex.

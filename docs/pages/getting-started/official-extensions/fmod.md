@page start_ext_fmod FMOD: getting started

@tableofcontents

FMOD Studio is where the sound people work: they build events there, mix them
and export banks. This extension loads those banks, turns every event into an
asset you can drop on a node, and plays it from the editor, Lua or C++.

You need an FMOD Studio project to follow along. If you don't have one, get FMOD
Studio from [fmod.com/download](https://www.fmod.com/download) and use one of its
example projects.

\note FMOD is a commercial product by Firelight Technologies with its own license,
separate from Toast Engine's. Read the terms at
[fmod.com/licensing](https://www.fmod.com/licensing) before you ship a game with it.

## Add the extension

1. Open **Toast Engine > Extensions**.
2. Paste `https://github.com/nullptr-studios/toast-fmod` into the bar at the top and
   press the add button.
3. Wait for the card to finish building.

@image html ext_fmod_add.svg "The bar at the top of the Extensions page: the address (1) and the add button (2)"

The FMOD libraries come with it, so there's no SDK to install. It doesn't depend on
any other extension, or on a renderer.

## Bring your banks in

@dot
digraph banks {
  rankdir=LR; nodesep=0.25;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=10];
  edge [color="#888888"];
  studio [label="FMOD Studio\nBuild"];
  strings [label="Master.strings.bank\nthe names"];
  master [label="Master.bank\nthe mixer"];
  other [label="SFX.bank, Music.bank...\nthe sounds"];
  events [label="events, buses, VCAs\nas assets", color="#E5322D"];
  auto [label="loaded for you"];
  ctx [label="AudioContext node"];
  studio -> strings; studio -> master; studio -> other;
  strings -> events [label="import", fontcolor="#eeeeee", fontname=Helvetica, fontsize=9];
  strings -> auto; master -> auto; other -> ctx;
}
@enddot

1. In FMOD Studio, assign your events to a bank and build (**File > Build**).
2. Find the `.bank` files it wrote. There's always a `Master.bank` and a
   `Master.strings.bank`, and one more file per bank you made.
3. Drop all of them on a folder of the Asset Browser, `assets/audio` for instance.
4. Leave the options as they are and import.

The banks are copied in, and next to them you get one small file per event, bus and
VCA. Those come from the strings bank, so if you only see banks, that's the file you
forgot.

@image html ext_fmod_events.svg "Events in the Asset Browser. The folders (1) follow the ones in FMOD Studio, and every event is a card (2) you can drag onto a node"

The log should now say `Master banks loaded`. Before the import it says this instead,
which is normal in a project with no banks:

```
Master.bank or Master.strings.bank is not imported yet; audio stays silent until both are
```

If your master bank isn't called Master, put its name in the **Master bank** setting
(@ref manual_ext_fmod_settings) and restart.

## Hear something

The master banks load by themselves. Any other bank needs a node to load it:

1. Add an **AudioContext** to your scene and put your banks in **Banks**. Skip the two
   master ones.
2. Add an **AudioListener** as a child of your camera. These are the ears.
3. Add an **AudioEmitter3D** where the sound should be, and pick an event in **Audio
   Event**.
4. Turn on **Play On Enable** and press play.

@image html ext_fmod_nodes.svg "Type Audio in the new node window to see what the extension adds. The gray ones are base types, which you can't create"

@image html ext_fmod_context.svg "An AudioContext with nothing in Banks (1) warns you about it"

@image html ext_fmod_emitter.svg "An AudioEmitter3D with an event picked (1). Play On Enable (2) starts it with the scene, and Play (3) lets you hear it right now"

In a hurry? The emitter's **Play** button works without pressing play in the editor.
For a 3D event, remember that you hear it from the listener's place and not from the
editor camera's, so a far away emitter may be silent.

## Play it from Lua

A one-shot needs no node at all:

```lua
local M = {}

function M:begin()
    audio.play("event:/UI/Click")
end

return M
```

Use a path from your own project. FMOD Studio copies it for you: right-click an event
and pick **Copy Path**.

`audio.play` returns a handle, a number you use to talk to that sound later:

```lua
local M = {}

function M:begin()
    self._engine = audio.play("event:/Vehicles/Engine")
    audio.setEventParameter(self._engine, "RPM", 1200)
end

function M:onDisable()
    audio.stop(self._engine)        -- fades out, pass false as well to cut it
end

return M
```

A path that doesn't exist gives you 0 and says nothing in the log. So when a sound is
missing, `print` the handle first.

## If it's silent

| Look at | Because |
|---|---|
| The log says `... is not imported yet` | One of the two master banks is missing, or has another name |
| `audio.play` returns 0 | The path is wrong, or the bank with that event isn't loaded |
| The handle isn't 0 | It's playing. Check the distance to the listener, and the volumes |
| `FMOD could not be initialized` | FMOD found no way to open the audio output. The rest of the engine keeps working |
| The event has a `.tae` but doesn't play | The `.tae` is only a name. The sound is in the bank, and an AudioContext has to load it |

From here, @ref manual_ext_fmod has every node and function, how to do music and ambience,
and the parts that don't work the way you'd expect.

@page manual_ext_fmod FMOD manual

@tableofcontents

Everything here runs on one FMOD Studio system that the extension owns. It starts with
the engine, loads the master banks of your project, and gets updated once a frame after
your nodes. You reach it through nodes, through the `audio` table in Lua, or through
`audio/audio.hpp` in C++.

This page is about our side. How to build an event, a snapshot or a parameter is in
[FMOD Studio's own manual](https://www.fmod.com/docs/2.03/studio/mixing.html), and if
you've never imported a bank, @ref start_ext_fmod is shorter.

## Three ways to play a sound

| | Where it sounds | Same event twice | Use it for |
|---|---|---|---|
| `audio.play()` | A 3D event starts at the listener and stays there | They overlap | UI, one-shots, anything started from code |
| AudioEmitter | Nowhere in particular. A 3D event follows the listener | **They share one instance** | Narration, a stinger, a single loop |
| AudioEmitter3D and the shapes | At the node | Each node has its own | Everything that's in the world |

The middle row catches people. AudioEmitter keeps one instance per *event*, not per node,
so two of them with the same event restart each other's sound, and stopping one stops
both.

## Banks and assets

### Which file is which

| File | Asset | What it's for |
|---|---|---|
| `Master.strings.bank` | Audio Strings | The names. Without it FMOD can't find `event:/...` |
| `Master.bank` | Audio Bank | The mixer: buses, VCAs and snapshots |
| Any other `.bank` | Audio Bank | The events assigned to it, and their sounds |
| `.tae` | Event | One event |
| `.tbus` | Bus | One mixer bus |
| `.tvca` | VCA | One VCA |
| `.taport` | Port | One output port |
| `.tasnap` | Snapshot | One mixer snapshot |

The last five are written when you import the strings bank. They're a few lines of TOML
with a path and a GUID, and no sound:

```toml
schema = "EsFCxxgiok0"
type = "event"
name = "Open"
path = "event:/SFX/Doors/Open"
guid = "{852d338b-9399-4bed-93f7-c8d2978d2969}"
```

Nodes find the event by its GUID. That's why renaming or moving an event in FMOD Studio
doesn't break your scenes, while a path in a script does break. They're read only in the
editor, because the next import would overwrite your changes.

### Import options

The strings bank has these, all on by default:

| Option | What it does |
|---|---|
| Follow Folder Structure | `event:/SFX/Doors/Open` goes to `SFX/Doors/Open.tae`. When off, every event goes straight in the destination folder |
| Import Events, Import Buses, Import VCAs, Import Ports, Import Snapshots | Writes the files of that kind |

A regular bank has one, **Overwrite**, also on: whether to replace the bank if it was
already imported.

Characters that Windows doesn't allow in a file name become `_`. The root bus, whose
path is just `bus:/`, is saved as `Master Bus.tbus`.

\warning Only events get folders. Buses, VCAs, ports and snapshots all go in the
destination folder with the last part of their name, so `bus:/SFX/Voices` and
`bus:/Music/Voices` write the same `Voices.tbus` and the second one wins. Give them
different names in FMOD Studio, or use the full path from code.

When something changes in FMOD Studio, build and reimport: the strings bank if you added,
renamed or removed things, and every bank whose sounds changed. Banks that are already in
memory stay as they were, so reopen the project to be sure you're hearing the new ones.

### What gets loaded, and when

@htmlonly<pre class="mermaid">
flowchart TD
  A["Project opens"] --> B{{"Both master banks<br/>in the project?"}}
  B -- yes --> C["Strings bank, then master bank"]
  B -- no --> D["Warning in the log"]
  D -- "you import them" --> B
  C --> E["Paths, buses, VCAs<br/>and snapshots work"]
  F["A scene with an<br/>AudioContext loads"] --> G["Its banks load"]
  G --> H["Their events can play"]
  I["The scene is destroyed"] --> J["Its banks unload,<br/>their events stop"]
  K["Project closes"] --> L["Everything stops and unloads"]
</pre>
@endhtmlonly

The master banks are found by file name anywhere in the project, so put them where you
like, but keep the name. If FMOD Studio splits your banks into `.assets.bank` or
`.streams.bank` files, those aren't loaded for you, not even the master's. Add them to an
AudioContext.

### AudioContext

The node that keeps banks loaded. Its banks load while the scene loads, before any node
in it begins, so Play On Enable is safe next to it.

| In the Inspector | |
|---|---|
| Banks | The banks to load |
| Events | Read only, the path of every event in the loaded banks. Good for copying a path |
| Reload Banks | Unloads them all and loads the current list |

@image html ext_fmod_context.svg "A new AudioContext. The warning goes away once Banks (1) has something in it"

Changing the list while it's running does nothing until you press **Reload Banks**.

Don't put the same bank in two contexts that are alive together. FMOD refuses the second
one with `FMOD could not load a bank: ...`, and when the first context goes away, the
sounds go with it. If several scenes share a bank, use one context that outlives them.

## Listeners

**AudioListener** is a Node3D, and you normally want exactly one, under the camera.

| Field | Default | |
|---|---|---|
| Index | 0 | Which FMOD listener it is, 0 to 7 |
| Weight | 1 | How much it counts, 0 to 1 |
| Attenuation Override | none | A node to measure distances from instead |

The override is for third person cameras: you hear directions from the camera, but how
loud things are depends on the character. It has two limits today. It uses the node's
*local* position, so it's only right for a node whose parents are at the origin, and it's
updated only when the listener itself moves.

\note Leave Index at 0. FMOD has to be told how many listeners there are and we don't do
that yet, so split screen with several listeners doesn't work.

## Emitters

Four nodes play an event from the world. They're the same except for where the sound
comes from:

| Node | Sounds from | Its own fields | For example |
|---|---|---|---|
| AudioEmitter3D | The node | none | A radio |
| AudioSphereEmitter | The closest point of a sphere | Radius 2 | A crowd |
| AudioCapsuleEmitter | The closest point of a capsule | Radius 0.5, Half Height 1 | A stretch of river |
| AudioBoxEmitter | The closest point of a box | Extents 1, 1, 1 | A waterfall |

With a shape, walking along the river keeps the sound beside you instead of pointing at
the middle of it. Inside the shape the sound is right on you.

@dot
digraph shape {
  rankdir=LR; nodesep=0.3;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=10];
  edge [color="#888888", fontcolor="#888888", fontname=Helvetica, fontsize=9];
  shape [label="Shape\n(box, sphere, capsule)"];
  point [label="Closest point", color="#E5322D"];
  ears [label="AudioListener"];
  shape -> point [label="moves along it"];
  point -> ears [label="direction and distance"];
}
@enddot

Two details about the shapes. Extents is the *full* size of the box, and the node's scale
applies to it but not to a radius. The capsule lies along the node's forward axis (+Y), not
upright, so rotate the node to stand it up.

### Fields

AudioEmitter, the one without a position, has the first five.

| Field | Default | Range | |
|---|---|---|---|
| Audio Event | none | | What to play |
| Play On Enable | off | | Play when the node becomes enabled, never while you edit the scene |
| Volume | 1 | 0 to 1 | On top of the volume in FMOD Studio |
| Pitch | 1 | 0.5 to 2 | 2 is an octave up |
| Allow Fadeout | on | | Let the event fade out when it stops |
| Doppler Scale | 1 | 0 to 5 | How strong the doppler is, 0 for none |
| Calculate Velocity | on | | Work out the speed from the node's movement. Without it there's no doppler from the emitter |
| Override Attenuation | off | | Use the two distances below instead of the event's |
| Min Distance | 1 m | | Full volume up to here |
| Max Distance | 20 m | | The attenuation ends here |

A disabled node stops its sound. **Play** and **Stop** in the Inspector work while editing
too.

@image html ext_fmod_emitter.svg "An AudioEmitter3D in the Inspector: its event (1), Play On Enable (2) and the button to hear it without playing the scene (3)"

### From a script

| Call | |
|---|---|
| `emitter:play()` | Starts it. If it was already playing, it starts over |
| `emitter:stop()` | Stops it, fading if Allow Fadeout is on |
| `emitter:pause(true)` | Pauses, `false` resumes |
| `emitter:isPlaying()` | Also true while paused, false during the fade out |
| `emitter:setParameter("Speed", 0.5)` | Only while it's playing. Starting it again resets it |
| `emitter:dopplerScale(0)`, `:minDistance(2)`, `:maxDistance(50)`, `:overrideAttenuation(true)` | Heard right away, on the emitters with a position |

```lua
local M = {}

M.emitter = audio.AudioEmitter3D      -- picked in the Inspector

function M:begin()
    if not self.emitter then return end
    self.emitter.audio_started:connect(self, "onStarted")
    self.emitter:play()
    self.emitter:setParameter("Wetness", 0.8)
end

function M:onStarted(name)
    print("now playing " .. name)
end

return M
```

\note `emitter.volume = 0.3` and `emitter.pitch = 0.8` write the field, and an emitter only
reads those when it starts, so you'll hear them the next time it plays. There's no way
around it from Lua for a sound that's already playing: Lua finds the field before the
function of the same name. If you need to fade a sound from a script, play it with
`audio.play` and use `audio.setVolume`.

### Signals

| Signal | Carries | Fires |
|---|---|---|
| `audio_started` | event name | on `play()` |
| `audio_stopped` | event name | on `stop()` |
| `audio_paused` | true or false | on `pause()` |

None of them tells you that a sound ended by itself. Check `isPlaying()` for that.
AudioEmitter fires its signals on every call, even if the event couldn't start or nothing
was playing. The others only fire when something happened.

## Music

**MusicPlayer** plays the first track of its **Tracks** list when it's enabled. Play On
Enable is on here, unlike on the emitters. Volume and Pitch work as above. Disabling the
node fades the music out, if the event has a fade.

It also tells the game about the music's timeline. Give the event a tempo marker in FMOD
Studio and every beat arrives as an event, on the main thread and a frame late:

| Event | Fields |
|---|---|
| `MusicBeat` | `bar`, `beat` (both from 1), `position_ms`, `tempo`, `time_sig_upper`, `time_sig_lower` |
| `MusicMarker` | `name`, `position_ms` |
| `MusicStopped` | none. The track reached its end by itself |

```lua
local M = {}

function M:begin()
    self.listener:subscribe(Events.MusicBeat, "onBeat")
    self.listener:subscribe(Events.MusicMarker, "onMarker")
end

function M:onBeat(e)
    if e.beat == 1 then
        self.scale = vec3(1.2, 1.2, 1.2)      -- pulse on the first beat of each bar
    end
end

function M:onMarker(e)
    if e.name == "Drop" then print("here it comes") end
end

function M:tick()
    self.scale = self.scale + (vec3(1, 1, 1) - self.scale) * 0.1
end

return M
```

They don't say which player or track they came from, so with two players going you can't
tell them apart.

The rest of MusicPlayer (choosing another track, crossfades, moving along the timeline) exists
in C++, but Lua and other extensions can't reach it yet. For now, do your transitions inside
one FMOD event, start it with `audio.play` and drive it with a parameter. FMOD Studio is very
good at that part:

```lua
self._music = audio.play("event:/Music/Level")
audio.setEventParameter(self._music, "Intensity", 2)
```

Music started this way doesn't send the three events above, since those come from the node.

## Volumes

Two nodes react to the listener being inside a box. Both are volumes, so they share the
usual fields (@ref manual_picking): Is Global (off), Priority (0), Weight (1) and Blend
Distance (0 m). Size the box with the node's scale. Priority does nothing in these two,
and their `node_entered` and `node_exited` signals never fire.

### SnapshotVolume

Applies a mixer snapshot while you're inside: a muffled cave, everything underwater.

| Field | Default | |
|---|---|---|
| Snapshot | none | The `.tasnap` to apply |
| Fade In | 0.2 s | From nothing to full |
| Fade Out | 0.2 s | From full to nothing |

With a Blend Distance the snapshot comes in gradually as you get close, and the fades only
limit how fast that can change.

For the gradual part to work, the snapshot's intensity has to be exposed as a parameter in
FMOD Studio. If it isn't, the snapshot just turns on and off. We send a value from 0 to 1,
so check how the parameter's range is set up in your project: on a scale that goes to 100,
1 is next to nothing.

Use one volume per snapshot. Two with the same one fight over its intensity.

### AmbienceVolume

Plays random one-shots at random spots of the box: birds, creaking wood, distant thunder.

| Field | Default | Range | |
|---|---|---|---|
| Audio Events | empty | | One is picked at random each time |
| Min Interval | 2 s | 0.25 to 30 | Shortest wait |
| Max Interval | 8 s | 0.25 to 60 | Longest wait |
| Volume | 1 | 0 to 1 | |

The first one plays the moment you walk in. If Is Global is on, they all sound from the
node's position, since there's no box to pick from.

@image html ext_fmod_ambience.svg "An AmbienceVolume with one event to pick from (1), waiting between 2 and 8 seconds each time (2)"

\warning Only put one-shots here. Nothing ever stops these sounds, so a looping event plays
until its bank unloads, and another one joins it every few seconds.

## The Lua table

| Function | |
|---|---|
| `audio.play(event)` | Starts an event and returns its handle, 0 if it couldn't |
| `audio.stop(handle, fade)` | Stops it. `fade` is true if you leave it out |
| `audio.pause(handle, paused)` | Pauses or resumes |
| `audio.isPlaying(handle)` | False once you called `stop`, even while it fades |
| `audio.setVolume(handle, v)` | 1 is the volume from FMOD Studio |
| `audio.setPitch(handle, p)` | 1 is unchanged |
| `audio.setEventParameter(handle, name, v)` | A parameter of that one sound |
| `audio.setParameter(name, v)` | A **global** parameter |
| `audio.setBusVolume(bus, v)` | A mixer bus |
| `audio.setVcaVolume(vca, v)` | A VCA |
| `audio.setMasterVolume(v)` | Everything, 0 to 1 |
| `audio.isRunning()` | False if FMOD couldn't start |

A stopped or finished handle is safe to use, nothing happens. Except for the master, volumes
aren't limited to 1.

### Naming things

Where it says event, bus or vca you can write any of these:

| You write | Example | Needs |
|---|---|---|
| An FMOD path | `"event:/SFX/Doors/Open"`, `"bus:/SFX"`, `"vca:/Music"` | the strings bank |
| A GUID | `"{852d338b-9399-4bed-93f7-c8d2978d2969}"` | |
| An asset URI | `"assets://audio/SFX/Doors/Open.tae"` | that file |

All of them need the event's bank to be loaded. A wrong path is silent and returns 0, while a
wrong URI logs `audio.play: '...' is not an audio event`.

### An options menu

Players expect separate sliders for music and effects. Make a VCA for each in FMOD Studio
and set them:

```lua
local M = {}

function M:onMusicSlider(value)         -- 0 to 1
    audio.setVcaVolume("vca:/Music", value)
end

function M:onEffectsSlider(value)
    audio.setVcaVolume("vca:/SFX", value)
end

return M
```

FMOD doesn't remember these between runs, so save them with your own settings and set them
again at the start.

## C++

Game code and other extensions get the same functions, as `audio::` in `audio/audio.hpp`. Add
the extension to your `dependencies` (@ref manual_extensions) and include it:

```cpp
#include <audio/audio.hpp>
#include <audio/audio_events.hpp>
#include <toast/events/listener.hpp>
#include <toast/log.hpp>
#include <toast/world/node.hpp>

class [[ToastNode]] Jukebox : public toast::Node {
	event::Listener m_events;
	audio::EventHandle m_song = 0;

public:
	void begin() {
		m_events.subscribe<audio::MusicMarker>([](audio::MusicMarker& e) {
			TOAST_INFO("Jukebox", "Reached {}", e.name);
		});
		m_song = audio::play("event:/Music/Theme");
		audio::setParameter(m_song, "Intensity", 1.0F);
	}

	void end() { audio::stop(m_song); }
};
```

| Lua | C++ |
|---|---|
| `audio.setEventParameter(handle, name, v)` | `audio::setParameter(handle, name, v)` |
| `audio.setParameter(name, v)` | `audio::setGlobalParameter(name, v)` |
| `audio.play(event)` | `audio::play(name)`, or `audio::play(uid)` with an event asset's UID |

The others have the same name in both. You can call them from any tick function.

The node classes aren't exported, so C++ outside this extension can't call
`AudioEmitter3D::play()`. Put the emitter in the scene and drive it from a script, or use a
handle.

## Settings {#manual_ext_fmod_settings}

On the **FMOD** page of Project Settings, or as `audio.*` in the console (@ref manual_settings):

| Setting | Key | Default | |
|---|---|---|---|
| Master volume | `audio.master_volume` | 1 | Applied as soon as it changes |
| Live update | `audio.live_update` | on in debug builds, off otherwise | Needs a restart |
| Master bank | `audio.master_bank` | `Master` | Without `.bank`. Needs a restart |

`audio.setMasterVolume()` doesn't touch the setting. If the setting changes later, it wins.

@image html ext_fmod_settings.svg "The FMOD page of the settings"

**Live update** lets FMOD Studio connect to the running game, so you can move a fader and hear
it in place. Turn it on, restart, run the game and pick **File > Connect to Game** in
FMOD Studio. Leave it off in the version you ship.

## Messages

Inspector messages:

| Message | Fix |
|---|---|
| AudioEmitter requires an AudioEvent | Pick an event |
| 3D audio emitters require an AudioEvent | Pick an event |
| Attenuation distances must be non-negative | Also shown when Max Distance is below Min Distance |
| Audio emitter shape must be non-negative | A radius, half height or extent is below 0 |
| AudioContext requires at least one AudioBank | Fill in Banks |
| MusicPlayer requires one valid track | Fill in Tracks |
| SnapshotVolume requires an AudioSnapshot | Pick a snapshot |
| Snapshot fade times must be non-negative | Fix Fade In or Fade Out |
| AmbienceVolume requires one AudioEvent | Fill in Audio Events |
| Max must be at least Min | Swap the intervals |

In the log, under `Audio`:

| Message | What happened |
|---|---|
| `FMOD could not be created: ...`, `FMOD could not be initialized: ...` | FMOD didn't start, and the text after it is FMOD's reason. The game runs without sound |
| `Master.bank or Master.strings.bank is not imported yet; audio stays silent until both are` | Import both, or fix the Master bank setting |
| `FMOD could not load a bank: ...` | Usually the bank is already loaded, or it was built by a newer FMOD Studio |
| `Could not find FMOD event description for GUID: ...` | An AudioEmitter's event isn't in any loaded bank |
| `... has no audio event to play` | `play()` on an emitter without an event |
| `Bus not found: ...`, `VCA not found: ...` | A wrong name, or the master bank isn't loaded |
| `Could not set the global parameter ...` | It doesn't exist, or it isn't global. Use `setEventParameter` for the others |
| `Snapshot event not found: ...` | The snapshot isn't in a loaded bank |
| `cannot write ...` | The import couldn't write one of the asset files |

The 3D emitters and `audio.play` say nothing when the event isn't in a loaded bank. If one is
silent, look for its path in the **Events** list of your AudioContext.

A debug build of the engine also uses FMOD's logging libraries and prints what FMOD itself has
to say.

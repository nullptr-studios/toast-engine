@page manual_ext_steamworks Steamworks manual

@tableofcontents

Everything a game can call. If you haven't added the extension yet, start with
@ref start_ext_steamworks. In Lua it all lives in the `steam` table, in C++ in the
`steam` namespace with the same names (`#include <steam/steam.hpp>`).

## How it connects

@htmlonly
<pre class="mermaid">
stateDiagram-v2
  [*] --> Offline
  Offline --> Connected: a scene plays
  Offline --> Failed: Steam isn't running
  Connected --> Offline: the scene stops, the project closes
  Failed --> Connected: the next time a scene plays
</pre>
@endhtmlonly

The player connects when the project loads. The editor connects when a scene
starts playing, or when you press **Connect now** in the Steam tool. If Steam isn't
there, the game goes on without it and the log says why.

Nothing raises an error when Steam is missing. Calls return `false`, `0`, `nil` or an empty
table, so you don't need an `if steam.isConnected()` around each one.

| Function | What it returns |
|---|---|
| `steam.isConnected()` | Whether calls work |
| `steam.statusText()` | The status as a sentence, with Steam's reason after a failure |
| `steam.appId()` | App ID in use |
| `steam.userId()` | Id of the signed-in user |
| `steam.userName(user)` | A display name, yours without an argument |
| `steam.language()` | Language picked for the game in Steam, such as `english` or `latam` |
| `steam.friends()` | Friends: `id`, `name`, `online`, `in_game` |

Ids are 64-bit integers, and Lua keeps them exactly. If you write one to a JSON file,
write it as text. Many JSON readers round numbers that long.

## Settings

They're in **Project Settings > Steamworks** and saved in `config/steam.toml`.

| Setting | Default | Effect |
|---|---|---|
| `steam.app_id` | 480 | Which Steam app the game is. Changing it needs a restart |
| `steam.editor_play` | true | Connect while a scene plays in the editor |
| `steam.drm` | false | Release builds only run through Steam, for accounts that own the game |

## Events {#manual_ext_steamworks_events}

Answers that take time arrive as events. Subscribe on a node's listener:

```lua
function M:init()
    self.listener:subscribe(Events.SteamLobbyJoined, "onLobby")
end

function M:onLobby(e)
    toast.info(e.ok and "inside" or e.error)
    return false
end
```

| Event | Fields | When |
|---|---|---|
| `SteamConnectionChanged` | `connected` | Steam connected or disconnected |
| `SteamOverlayChanged` | `open` | The overlay opened or closed |
| `SteamAchievementStored` | `id` | Steam saved an achievement |
| `SteamLeaderboardLoaded` | `board`, `ok` | `leaderboards.load()` finished |
| `SteamScoreSubmitted` | `board`, `ok`, `improved`, `rank` | `leaderboards.submit()` finished |
| `SteamScreenshotRequested` | none | A screenshot was asked for while hooked |
| `SteamScreenshotReady` | `screenshot`, `ok` | A screenshot is in the library |
| `SteamLobbyJoined` | `lobby`, `ok`, `created`, `error` | `lobby.create()` or `lobby.join()` finished |
| `SteamLobbyMember` | `member`, `name`, `joined` | Somebody entered or left |
| `SteamLobbyDataChanged` | `member` | Lobby data changed, or a member's when `member` isn't 0 |
| `SteamLobbyChat` | `sender`, `text` | A chat message, your own included |
| `SteamLobbiesFound` | `count` | `lobby.search()` finished |
| `SteamLobbyInviteAccepted` | `lobby`, `from` | An invite was accepted while the game runs |
| `SteamJoinRequested` | `connect`, `from` | **Join Game** was pressed on a friend with a `connect` presence |
| `SteamSessionRequest` | `peer` | Somebody outside the lobby wants to send messages |
| `SteamSessionFailed` | `peer`, `reason` | A connection failed or was lost |

In C++ they're in `<steam/steam_events.hpp>`.

## Achievements

You define them on the Steamworks site and publish them. The game only says
when.

| Function | What it does |
|---|---|
| `steam.achievements.unlock(id)` | Gives the player one and stores it. Doing it twice is harmless |
| `steam.achievements.isUnlocked(id)` | Whether the player has it |
| `steam.achievements.showProgress(id, current, maximum)` | A popup such as "7/10". It doesn't save anything |
| `steam.achievements.list()` | All of them: `id`, `name`, `description`, `hidden`, `unlocked`, `unlock_time` |
| `steam.achievements.clear(id)` | Locks one again, for testing |

`name` and `description` come in the player's language if you translated them on the site.

## Stats

| Function | What it does |
|---|---|
| `steam.stats.get(name)` | The value, `nil` if Steam doesn't know it |
| `steam.stats.set(name, value)` | Changes it |
| `steam.stats.add(name, amount)` | Adds, 1 without an amount |
| `steam.stats.store()` | Sends the changes now |
| `steam.stats.resetAll(achievements_too)` | Everything back to its default, for testing |

A stat is an integer or a float on the site. You don't have to say which, the extension finds out. A
fraction written to an integer stat is rounded.

Changes are sent within a minute and when the game closes, so you can call `add` as often as
you like. Call `store()` at a moment that matters, such as the end of a match.

An achievement tied to a stat on the site is earned by itself once the stat gets there. For "win 100
games" that's all you need: `steam.stats.add("NumWins")`.

## Leaderboards

```lua
function M:init()
    self.listener:subscribe(Events.SteamLeaderboardLoaded, "onBoard")
    steam.leaderboards.load("Quickest Win", steam.leaderboards.Range.around, 10)
end

function M:onBoard(e)
    for _, entry in ipairs(steam.leaderboards.entries(e.board)) do
        toast.info(entry.rank .. ". " .. entry.name .. "  " .. entry.score)
    end
    return false
end
```

| Function | What it does |
|---|---|
| `steam.leaderboards.submit(board, score, keep_best)` | Sends a score. With `keep_best`, the default, a worse one is ignored |
| `steam.leaderboards.load(board, range, count)` | Downloads up to 100 entries |
| `steam.leaderboards.entries(board)` | What the last `load` got: `user`, `name`, `rank`, `score` |

`Range` is `top`, `around` (the player and their neighbors) or `friends`. A score is
an integer, so store times in milliseconds.

The player's own game sends the score, which means a cheater can send any number. For a
competitive board, mark it as trusted on the site and submit from a server.

## Rich presence

What friends see under the player's name.

```lua
steam.presence.set("status", "Dust Temple, floor 3")
steam.presence.set("steam_display", "#Status_InLevel")
```

| Function | What it does |
|---|---|
| `steam.presence.set(key, value)` | Sets a key, an empty value removes it |
| `steam.presence.clear()` | Removes all of them |
| `steam.presence.get(user, key)` | Reads a friend's |

Some keys mean something to Steam:

| Key | Effect |
|---|---|
| `status` | Shown in "View game info" on the friends list |
| `steam_display` | The line under the name. It has to be a token from the [localization file](https://partner.steamgames.com/doc/features/enhancedrichpresence) you upload, not free text |
| `connect` | Adds **Join Game**. Its value comes back in `SteamJoinRequested` |
| `steam_player_group` | Groups players with the same value in the friends list |

## Cloud saves {#manual_ext_steamworks_cloud}

| Function | What it does |
|---|---|
| `steam.cloud.write(name, data)` | Writes a whole file, at most 100 MiB |
| `steam.cloud.read(name)` | Its contents, `nil` when it doesn't exist |
| `steam.cloud.exists(name)` | Whether it's there |
| `steam.cloud.remove(name)` | Deletes it from every computer |
| `steam.cloud.list()` | Files: `name`, `size`, `time` |
| `steam.cloud.quota()` | `total` and `available`, in bytes |
| `steam.cloud.isEnabled()` | Whether files sync. The player can turn it off |

Set the quota on the Steamworks site first, under **Cloud**. While it's 0, every
write fails.

With the cloud off, files are still written on that computer. They only stop
syncing, so there's no need for a second way to save.

If your game already saves to `saved://`, you don't have to change it.
[Auto-Cloud](https://partner.steamgames.com/doc/features/cloud#steam_auto-cloud) syncs a folder without any code: point
it at `saveData` in the install folder.

## The overlay

It runs in the player and never in the editor, where it would draw over the editor's own
windows. All of these return false there.

| Function | What it does |
|---|---|
| `steam.overlay.open(page)` | `friends`, `community`, `players`, `settings`, `officialgamegroup`, `stats` or `achievements` |
| `steam.overlay.openUrl(url)` | A web page |
| `steam.overlay.openStore(app)` | A store page, this game's without an argument |
| `steam.overlay.openInvite()` | The invite dialog of the current lobby |
| `steam.overlay.isOpen()` | Whether it's open |
| `steam.overlay.isAvailable()` | Whether it's ready, a few seconds after the start |

Pause a single player game when it opens:

```lua
function M:init()
    self.listener:subscribe(Events.SteamOverlayChanged, function(e)
        self.paused = e.open
        return false
    end)
end
```

\hood
The overlay hooks the graphics API as the swapchain is created. That's why the extension
loads before any renderer (`order = 120` in its manifest). If you write a renderer, don't
create its device in a static initializer.
\endhood

## Screenshots

The player's screenshot key works without any code. These are for the rest:

| Function | What it does |
|---|---|
| `steam.screenshots.take()` | The same as pressing the key |
| `steam.screenshots.add(file, width, height)` | Adds a JPEG, PNG or TGA by its absolute path |
| `steam.screenshots.addPixels(rgb, width, height)` | Adds raw RGB pixels, 3 bytes each |
| `steam.screenshots.setLocation(screenshot, location)` | Writes where it was taken |
| `steam.screenshots.hook(hooked)` | Sends `SteamScreenshotRequested` and leaves the picture to you |

Hook them when you want the picture without the HUD.

## Timeline

Steam can record the last minutes of play. The timeline puts your markers on
that recording, so players find the good moments.

```lua
steam.timeline.setMode(steam.timeline.Mode.playing)
steam.timeline.add({
    title = "Boss defeated",
    icon = "steam_crown",
    priority = 500,
    offset = -8,
    duration = 8,
    clip = steam.timeline.Clip.featured,
})
```

| Function | What it does |
|---|---|
| `steam.timeline.setMode(mode)` | Colors the bar: `playing`, `staging`, `menus` or `loading` |
| `steam.timeline.setDescription(text, offset)` | Says what's going on, until the next call |
| `steam.timeline.add(event)` | A marker, or a range with a `duration` |
| `steam.timeline.start(event)`, `finish(handle)` | A range whose end you don't know yet |
| `steam.timeline.remove(handle)` | Takes one off |
| `steam.timeline.startPhase(id)`, `endPhase()` | A match or a chapter |
| `steam.timeline.tagPhase(name, group, icon, priority)` | A tag such as the character played |
| `steam.timeline.setPhaseAttribute(group, value, priority)` | A text such as the final score |

Only `title` is required. The other fields are `description`, `icon`, `priority` (0 to 1000), `offset`
and `duration` in seconds, and `clip`.

## Lobbies {#manual_ext_steamworks_lobbies}

A game is in one lobby at a time.

| Function | What it does |
|---|---|
| `steam.lobby.create(type, limit)` | Makes one and enters, for 4 friends unless you say otherwise |
| `steam.lobby.join(lobby)`, `leave()` | Enters or leaves |
| `steam.lobby.current()` | Its id, 0 without one |
| `steam.lobby.owner()`, `isOwner()` | Who owns it. If they leave, Steam picks another member |
| `steam.lobby.members()` | Everybody: `id`, `name`, `owner` |
| `steam.lobby.setJoinable(joinable)` | Closes the door when the match starts |
| `steam.lobby.chat(text)` | A message to everybody, up to 4 KiB |
| `steam.lobby.invite(user)` | Invites a friend without the overlay |
| `steam.lobby.launchInvite()` | The lobby Steam started the game for, 0 for none |

| `steam.lobby.Type` | Who can enter |
|---|---|
| `private` | Invited players |
| `friends` | Friends of the members |
| `public` | Everybody, and searches find it |
| `invisible` | Searches find it, but friends don't see it |

### Data and searches

A lobby holds small texts that every member can read. So does each member.

```lua
if steam.lobby.isOwner() then
    steam.lobby.setData("map", "dust_temple")
end
steam.lobby.setMemberData("ready", "yes")
```

`search` looks for them. It only finds lobbies where every value matches, and the results arrive
with `SteamLobbiesFound`:

```lua
steam.lobby.search({ map = "dust_temple" }, 20)

-- in the event
for _, found in ipairs(steam.lobby.results()) do
    toast.info(steam.lobby.data("map", found.id) .. " " .. found.members .. "/" .. found.limit)
end
```

`setData` works for the owner, everybody else gets `false`. While you test with App ID 480, add
a key of your own, such as your studio's name, to every lobby and search. Otherwise you'll find strangers' lobbies.

## Networking between players {#manual_ext_steamworks_net}

Messages go through Valve's relay network. Nobody opens a port and no player sees another's
address.

@htmlonly
<pre class="mermaid">
sequenceDiagram
  participant A as Player A
  participant V as Valve's relays
  participant B as Player B
  A->>V: net.send(B, data)
  V->>B: first message
  Note over B: same lobby: accepted<br/>otherwise SteamSessionRequest
  B->>V: net.receive() returns it
  B->>V: net.send(A, data)
  V->>A: connected both ways
</pre>
@endhtmlonly

| Function | What it does |
|---|---|
| `steam.net.send(peer, data, reliable, channel)` | Sends bytes and connects first if needed |
| `steam.net.broadcast(data, reliable, channel)` | The same, to everybody else in the lobby |
| `steam.net.receive(channel)` | Takes what arrived: `sender`, `data` |
| `steam.net.accept(peer)` | Lets in somebody from outside the lobby |
| `steam.net.close(peer)` | Closes a connection. Leaving the lobby closes them all |
| `steam.net.connection(peer)` | `connected`, `ping` in milliseconds and `quality` from 0 to 1 |

There's nothing to open or listen on. Call `receive` every tick for each channel you use.

**Reliable** messages arrive for sure and in order, at the cost of waiting when a packet
gets lost. Use them for anything that happens once: a door opened, a round
ended. For positions you send 20 times a second pass `false`, since the next one
replaces it anyway. Keep unreliable messages under 1200 bytes so they fit in a packet.

```lua
-- 20 times a second
steam.net.broadcast(string.pack("<fff", self.position.x, self.position.y, self.position.z), false, 1)

-- every tick
for _, message in ipairs(steam.net.receive(1)) do
    local x, y, z = string.unpack("<fff", message.data)
end
```

\warning Treat what arrives as untrusted. Another player's game can be modified and send anything, so check lengths
before unpacking.

## DRM {#manual_ext_steamworks_drm}

With **DRM in release builds** on, a release build checks two things before the game starts:

@htmlonly
<pre class="mermaid">
flowchart TD
  A[player.exe starts] --> B{{Started by Steam?}}
  B -- no --> C[Asks Steam to start it, then closes]
  B -- yes --> D{{Steam running and connected?}}
  D -- no --> E[Message box, closes]
  D -- yes --> F{{Account owns the App ID?}}
  F -- no --> E
  F -- yes --> G[The game starts]
</pre>
@endhtmlonly

Development builds and the editor never check, so you can keep the switch on while you work.

It stops someone from copying the folder to a friend. It does not stop a person who
is willing to modify the files, and neither does anything else we could write. It's also not
Valve's [Steam DRM wrapper](https://partner.steamgames.com/doc/features/drm), which encrypts the
executable. That's a tool you run on your own build with your partner account, and you can use
it on `player.exe` as well.

\hood
The switch isn't a setting inside a pak, where a text editor would be enough to turn it off. It's a
byte in the extension's library that the editor's build step changes. At startup the extension
calls `SteamAPI_RestartAppIfNecessary`, connects, and calls `BIsSubscribed`.
\endhood

## From C++

```cpp
#include <steam/steam.hpp>
#include <steam/steam_events.hpp>

void Goal::reached() {
	steam::achievements::unlock("ACH_WIN_ONE_GAME");
	steam::stats::add("NumWins", 1.0);
}
```

Every function is thread-safe. Add `com.nullptr.toast.steamworks` to your extension's
dependencies to link against it.

For something we don't wrap, such as Workshop items or the inventory, include
`<steam/sdk.hpp>`. It brings in Valve's own headers, and `SteamUGC()` and the rest work while
`steam::isConnected()` is true. Don't call `SteamAPI_Init` or `SteamAPI_RunCallbacks`, the
extension already does.

## Messages in the log

| Message | What to do |
|---|---|
| `Could not connect to Steam with App ID ...` | Start Steam. If it's running, check that your account has that App ID |
| `There's no achievement called ... in App ID ...` | Check the spelling, and that you published it on the site |
| `Steam refused ... for the stat ...` | The value breaks a limit you set, such as "increment only" |
| `There's no leaderboard called ...` | Create it on the site. The game doesn't create boards |
| `Could not write ... to the cloud` | The quota is full or 0, or the name has `..` in it |
| `Steam refused the rich presence key ...` | A key has at most 63 characters and a value 255 |
| `Could not send ... bytes to ...` | The message is over 512 KiB, or the peer can't be reached |

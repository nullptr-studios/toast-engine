@page start_ext_steamworks Steamworks: getting started

@tableofcontents

This extension connects your game to Steam: achievements, stats, leaderboards,
cloud saves, rich presence, the overlay, lobbies and networking between players.
It's built on Valve's [Steamworks SDK](https://partner.steamgames.com/doc/sdk).

If you've done this in another engine you may remember `steam_appid.txt`,
environment variables and preprocessor symbols. There's none of that here. You
download the SDK, add the extension and type your App ID in a settings page.

## Get the SDK

1. Sign in at [partner.steamgames.com](https://partner.steamgames.com/downloads/list)
   with your Steam account.
2. Download the newest **Steamworks SDK**. It's a file called
   `steamworks_sdk_<version>.zip`.
3. Leave the zip in your Downloads folder.

The license doesn't let us put Valve's files in our repository, which is why this
step is yours. You do it once per computer.

## Add the extension

1. Open **Toast Engine > Extensions**.
2. Paste `https://github.com/nullptr-studios/toast-steamworks` into the bar at the
   top and press the add button.
3. Wait for the card to finish building.

The build finds the newest SDK zip in Downloads and unpacks it into
`~/.toast/steamworks`. If you download the SDK later, open **Project Settings >
Steamworks** and press **Choose SDK zip**.

@image html ext_steam_settings.svg "The Steamworks page of Project Settings: the SDK and the connection (1), the App ID (2) and the DRM switch (3)"

Without the SDK the extension still builds. Every call does nothing and the log
says why, so a teammate who doesn't have it can open the project.

## Set the App ID

Type it in **App ID** on that page and save. If your game isn't on Steam yet, leave
**480**. That's Spacewar, Valve's public test game. Every Steam account can use
it, and it has achievements, stats and leaderboards to try things with.

\warning With 480, your friends see you playing Spacewar. Lobby searches also find
the lobbies of everybody else who is testing with it.

## Look at it from the editor

Start Steam and sign in. Then open **Tools > Steam** and press **Connect now**.

@image html ext_steam_tool.svg "The Steam tool connected to Spacewar: who is connected (1), the tabs (2), and an achievement with its padlock button (3)"

The padlock next to an achievement gives it to you, and pressing it again takes it
away. They're real: with 480 they go on your own profile, so lock them again
when you're done.

## Give one from a script

```lua
-- finish_line.lua
local M = {}

function M:onCrossed()
    steam.achievements.unlock("ACH_WIN_ONE_GAME")
    steam.stats.add("NumWins")
end

return M
```

Call `onCrossed` from whatever ends your race. Press **F5** and the extension connects
when the scene starts, then disconnects when it stops. Both names belong to
Spacewar. Yours come from the Steamworks site, under **Technical Tools > Edit
Steamworks Settings > Stats & Achievements**, and you have to *publish* them there before
Steam knows them.

The overlay's popup doesn't show in the editor, because the overlay only runs in the
built game. The tool shows the achievement as unlocked right away.

## Save to the cloud

```lua
function M:save()
    steam.cloud.write("save.txt", tostring(self.level))
end

function M:init()
    self.level = tonumber(steam.cloud.read("save.txt") or "") or 1
end
```

`read` returns `nil` when the file doesn't exist and also when Steam isn't
running, so there's always a starting level.

## Invite a friend

A lobby is a room on Steam's servers. Once two players are in the same one, they
can send each other messages without knowing any address.

```lua
local M = {}

function M:init()
    self.listener:subscribe(Events.SteamLobbyJoined, "onLobby")
    self.listener:subscribe(Events.SteamLobbyInviteAccepted, "onInvite")
end

function M:begin()
    local invited = steam.lobby.launchInvite()
    if invited ~= 0 then
        steam.lobby.join(invited)
    else
        steam.lobby.create(steam.lobby.Type.friends, 4)
    end
end

function M:onLobby(e)
    if e.ok then steam.overlay.openInvite() end
    return false
end

function M:onInvite(e)
    steam.lobby.join(e.lobby)
    return false
end

function M:tick()
    for _, message in ipairs(steam.net.receive()) do
        toast.info(steam.userName(message.sender) .. " says " .. message.data)
    end
end

return M
```

There are two ways in. A friend who accepts while your game is running arrives as
`SteamLobbyInviteAccepted`. One who had it closed gets the game started by Steam,
and `launchInvite()` has the lobby.

To test this you need two computers and two Steam accounts, since Steam lets an
account play in one place at a time.

## Ship it

1. Set your own App ID.
2. If you want DRM, turn on **DRM in release builds**.
3. Run **Build project (release)** and upload the `build` folder with
   [SteamPipe](https://partner.steamgames.com/doc/sdk/uploading), without `saveData`.
4. Set `player.exe` as the executable in the launch options on the Steamworks site.

The Steam library is already in `build/extensions`. @ref manual_ext_steamworks_drm says
what the switch does and doesn't protect.

## When nothing happens

| Look at | Because |
|---|---|
| The log says `Could not connect to Steam` | Steam isn't running, or your account doesn't have the App ID |
| The log says the SDK is missing | Choose the zip in **Project Settings > Steamworks** |
| `There's no achievement called ...` | A typo, or you haven't published it on the Steamworks site |
| `steam.overlay.open()` returns false | You're in the editor, or the game started less than a few seconds ago |
| A lobby has only you in it after an invite | Both players need the same App ID |

@ref manual_ext_steamworks has every function and event.
@ref editor_ext_steamworks covers the editor side.

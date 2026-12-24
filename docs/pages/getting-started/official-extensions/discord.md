@page start_ext_discord Discord: getting started

@tableofcontents

This extension puts your game on Discord. The player's profile says what they're
doing, friends can join them with a click, and if you want it, your game gets
a friends list with direct messages. It can also run lobbies with voice chat. It's built on
Discord's [Social SDK](https://discord.com/developers/docs/discord-social-sdk/overview).

You need two things from Discord, both free: an application, which gives you an
Application ID, and the SDK itself. We can't ship the SDK with the extension, so
you download it once.

## Make the application

1. Open [discord.com/developers/applications](https://discord.com/developers/applications)
   and create an application. Its name is what profiles show after "Playing".
2. Copy the **Application ID** from **General Information**.
3. Under **OAuth2**, add `http://127.0.0.1/callback` as a redirect and turn on
   **Public Client**. Without both, sign-in fails. Presence works without them.
4. Under **Games > Social SDK**, fill the short form and accept the terms
   to download the SDK. It's a file called `DiscordSocialSdk-<version>.zip`.

Leave the zip in your Downloads folder.

## Add the extension

1. Open **Toast Engine > Extensions**.
2. Paste `https://github.com/nullptr-studios/toast-discord` into the bar at the
   top and press the add button.
3. Wait for the card to finish building.

The build looks for the newest SDK zip in Downloads and unpacks what it needs
into `~/.toast/discord`, so there's nothing to point at. If you download the SDK
after adding the extension, open **Project Settings > Discord** and press
**Choose SDK zip**.

@image html ext_discord_settings.png "The setup card on the Discord page of Project Settings" width=720px

Without the SDK the extension still builds. Every call does nothing and the log
says why, so a teammate without it can open the project.

## Set the Application ID

Paste it in **Application ID** on the same settings page and save. That's the
only setting you have to touch.

## Show something on your profile

The Discord app has to be running on your computer. Open **Tools > Discord**,
fill in **Details** and **State** and press **Show on my profile**. Then look at your own profile
in Discord.

@image html ext_discord_tool.png "The Discord tool before an Application ID is set" width=340px

Now the same from a script. Presence needs no sign-in and no permission from the
player:

```lua
local M = {}

function M:begin()
    discord.presence.set({
        details = "Dust Temple, floor 3",
        state = "Exploring",
        start_time = os.time(),
    })
end

return M
```

Press play. In the editor the extension connects when a scene starts playing and
disconnects when it stops, so your profile goes back to normal by itself.

## Let friends join

An invite needs three things in the presence: a party with its size, plus a
secret. The secret is any string your game understands, such as a lobby code or
an address. Discord hands it to whoever joins.

```lua
local M = {}

function M:init()
    self.listener:subscribe(Events.DiscordJoin, "onJoin")
end

function M:begin()
    discord.presence.set({
        details = "Co-op run",
        party_id = "run-4821",
        party_size = 1,
        party_max = 4,
        join_secret = "4821-mwq7",
    })
end

function M:onJoin(e)
    toast.info("join the run with " .. e.secret)
    return false
end

return M
```

In a built game this also works while the game is closed: the extension tells
Discord where the executable is, and Discord starts it when somebody joins.

## Sign the player in

Anything social, from the friends list to voice chat, needs to know who the player is. Ask from a
button, not on startup:

```lua
local M = {}

function M:init()
    self.listener:subscribe(Events.DiscordStatusChanged, "onStatus")
end

function M:onSignInPressed()
    discord.signIn()
end

function M:onStatus(e)
    if e.online then
        toast.info("hello " .. discord.currentUser().name)
    end
    return false
end

return M
```

Discord shows its own consent screen, in the app or in the browser. The next time
the game starts the player is signed in without being asked again.

For messages or lobbies, also turn on **Messages, lobbies and voice** in
the settings before the player signs in. It asks Discord for more permissions.

## If nothing shows up

| Look at | Because |
|---|---|
| The log says `No Application ID` | The setting is empty or isn't a number |
| The log says the SDK is missing | Choose the zip in **Project Settings > Discord**, the extension rebuilds |
| The status says Ready but the profile is empty | The Discord app isn't running, or **Activity Privacy** in Discord is off |
| Sign-in fails at once | The redirect or **Public Client** is missing in the portal |
| Buttons of the tool are gray | The extension was built without the SDK |

@ref manual_ext_discord lists every function with its events.
@ref editor_ext_discord covers the editor side.

@page manual_ext_discord Discord manual

@tableofcontents

Everything a game can call. If you haven't added the extension yet, start with
@ref start_ext_discord. In Lua it all lives in the `discord` table, in C++ in the
`discord` namespace with the same names (`#include <discord/discord.hpp>`).

## How it connects

@htmlonly
<pre class="mermaid">
stateDiagram-v2
  direction LR
  [*] --> Offline
  Offline --> Ready: game starts
  Ready --> Offline: project closes
  Ready --> SigningIn: signIn() or saved sign-in
  SigningIn --> Online: player allows it
  Online --> Ready: signOut()
  SigningIn --> Failed: refused, unreachable
  Failed --> SigningIn: signIn()
</pre>
@endhtmlonly

In **Ready**, presence works. Friends, messages, lobbies and voice need
**Online**. Nothing raises an error when called too early: it returns `false`, `0`
or an empty table, and the first time the log says what's missing.

The player build connects when the project loads. The editor connects when a
scene starts playing, or when you press **Connect** in the Discord tool.

Answers that take time arrive as events. Subscribe on a node's listener:

```lua
function M:init()
    self.listener:subscribe(Events.DiscordLobbyJoined, "onLobby")
end
```

## Settings

They're in **Project Settings > Discord**.

| Setting | Default | Effect |
|---|---|---|
| `discord.application_id` | empty | Your application, the extension does nothing without it |
| `discord.editor_play` | true | Connect while a scene plays in the editor |
| `discord.auto_sign_in` | true | Sign a returning player in when the game starts |
| `discord.voice_and_chat` | false | Ask for the permissions that messages, lobbies and voice need |
| `discord.details` | empty | First line of a presence shown as soon as the game starts |
| `discord.image` | empty | Large image of that presence |

## Signing in

| Function | What it does |
|---|---|
| `discord.signIn()` | Uses the saved sign-in, or asks the player |
| `discord.signOut()` | Signs out, revokes the token and deletes it |
| `discord.hasSavedToken()` | Whether `signIn()` can work without asking |
| `discord.isOnline()` | Whether social calls work |
| `discord.statusText()` | The status as a sentence, with Discord's reason after a failure |
| `discord.currentUser()` | The signed-in user |
| `discord.user(id)` | Any user Discord has told the game about |

A user is a table with `id`, `name`, `username`, `avatar_url`, `status`
(`online`, `idle`, `dnd`, `offline` or `unknown`) and `in_game`.

The sign-in is kept in `saved://discord/token`. On Windows it's encrypted with
the player's Windows account, elsewhere it's a file only they can read. Don't
commit it: add your saved folder to `.gitignore`.

\hood
The extension uses OAuth2 with PKCE as a public client, so there's no client
secret in your game. It stores the refresh token, never a password, and asks for
a new access token when the old one runs out.
\endhood

## Presence

`discord.presence.set(table)` replaces the whole presence. Empty fields are left
out. `clear()` removes it, `current()` returns the last one set.

| Field | Shows |
|---|---|
| `details` | First line |
| `state` | Second line |
| `large_image`, `large_text` | The big picture and its tooltip |
| `small_image`, `small_text` | The badge on its corner and its tooltip |
| `start_time` | Unix seconds, a timer counting up |
| `end_time` | Unix seconds, a countdown |
| `party_id`, `party_size`, `party_max` | "1 of 4", and what invites are tied to |
| `join_secret` | Given to whoever joins |

An image is either the name of an art asset you uploaded under **Rich Presence >
Art Assets** in the portal, or an `https` address. Discord takes 2 to 128 bytes
per text. The extension pads a single character and cuts longer text between
characters, so you don't have to.

Discord limits how often a presence can change. Update it when something changes,
not every tick.

## Invites

| Function | What it does |
|---|---|
| `discord.invites.send(user, message)` | Invites a friend to your party |
| `discord.invites.requestJoin(user)` | Asks to join theirs |
| `discord.invites.accept(message)` | Accepts an invite, or approves a request to join |
| `discord.invites.pending()` | Invites waiting: `message`, `sender`, `party_id`, `request` |

`send` and `requestJoin` need a signed-in player. Joining from the Discord app
doesn't: it arrives as `DiscordJoin` either way.

## Friends

| Function | What it does |
|---|---|
| `discord.friends.list()` | Discord friends and friends made in this game |
| `discord.friends.requests()` | Who's waiting for an answer |
| `discord.friends.add(username)` | Sends a game friend request |
| `discord.friends.accept(user)` | Accepts one |
| `discord.friends.remove(user)` | Removes a game friend |

A game friend only counts inside your game. The extension never removes anybody's
Discord friends.

## Messages

| Function | What it does |
|---|---|
| `discord.messages.send(user, text)` | Sends a direct message, `DiscordSent` follows |
| `discord.messages.load(user, limit)` | Asks for the conversation, `DiscordHistory` follows |
| `discord.messages.history(user)` | What the last `load` got, oldest first |
| `discord.messages.get(id)` | One message |

Only send what the player typed or pressed a button for. Discord's developer
policy doesn't allow a game to message on its own, and it caps some of these
features until you apply for higher limits.

## Lobbies

Players who join with the same secret end up in the same lobby. There's no list
of lobbies to browse: hand the secret around yourself, through a presence
`join_secret` for instance.

| Function | What it does |
|---|---|
| `discord.lobby.join(secret)` | Creates or enters it, `DiscordLobbyJoined` follows |
| `discord.lobby.leave()` | Leaves, ending the call too |
| `discord.lobby.current()` | Lobby id, 0 outside one |
| `discord.lobby.members()` | Users in it |
| `discord.lobby.chat(text)` | Sends to everybody, `DiscordMessage` brings it back |

```lua
function M:onJoin(e)
    discord.lobby.join(e.secret)
    return false
end

function M:onLobby(e)
    if e.ok then
        discord.voice.start()
    else
        toast.warn(e.error)
    end
    return false
end
```

## Voice

Voice belongs to the current lobby.

| Function | What it does |
|---|---|
| `discord.voice.start()` / `stop()` | Joins or leaves the call |
| `discord.voice.active()` | Whether the player is in it |
| `discord.voice.setMuted(bool)` / `isMuted()` | The microphone |
| `discord.voice.setDeafened(bool)` / `isDeafened()` | What the player hears |
| `discord.voice.setVolume(user, 0..200)` | One member, for this player only |
| `discord.voice.setOutputVolume(0..200)` | The whole call |
| `discord.voice.setInputVolume(0..100)` | The microphone level |

`DiscordSpeaking` says who is talking, for an icon over their head. We don't ship
Discord's Krisp noise cancellation, its models add about 33 MB to a game.

## Events

| Event | Fields | When |
|---|---|---|
| `DiscordStatusChanged` | `online`, `text` | The connection changed |
| `DiscordInvite` | `message`, `sender`, `request` | An invite or a request to join arrived |
| `DiscordJoin` | `secret` | The player is joining a party |
| `DiscordMessage` | `id`, `sender`, `lobby`, `text` | A message arrived, your own included |
| `DiscordSent` | `ok`, `id`, `error` | A send finished |
| `DiscordHistory` | `user`, `ok` | A conversation is ready |
| `DiscordFriendsChanged` | `user` | The list or somebody's status changed |
| `DiscordLobbyJoined` | `lobby`, `ok`, `error` | `join` finished |
| `DiscordLobbyMember` | `member`, `joined` | Somebody entered or left |
| `DiscordSpeaking` | `member`, `speaking` | Somebody started or stopped talking |

## Discord's own API

For what isn't wrapped, `#include <discord/sdk.hpp>` after your other headers and
ask for the client:

```cpp
#include <discord/sdk.hpp>

if (discordpp::Client* client = discord::client()) {
	client->OpenConnectedGamesSettingsInDiscord([](discordpp::ClientResult) { });
}
```

The extension already runs the callbacks each frame. Don't call
`discordpp::RunCallbacks` yourself, and don't replace the callbacks it set.

## Shipping

The Discord library is copied next to your game by the build, and Discord's
[Social SDK terms](https://support-dev.discord.com/hc/en-us/articles/30225844245271)
apply to the game you ship. We build and test on Windows. The build knows where
the Linux and macOS libraries are, but we haven't run it there yet.

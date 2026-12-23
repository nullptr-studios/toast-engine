@page editor_ext_discord The Discord tool

@tableofcontents

The extension adds two things to the editor: a panel on **Project Settings >
Discord** for the setup, and a tool in the drawer to try things without writing a
script.

## The settings panel

@image html ext_discord_settings.png "The card on top of the Discord settings, with the SDK installed" width=720px

The first row says which SDK is installed, in green, or that there's none, in
orange. **Choose SDK zip** takes the file you downloaded from Discord, unpacks it
into `~/.toast/discord` and rebuilds the extension, with the usual progress
window. A zip that isn't the Social SDK is refused and the old SDK stays.
**Developer portal** opens Discord's site in your browser. The title folds the
card away once you're set up.

The SDK is per computer, not per project. Import it once and every project uses
it. The settings under the card are described in @ref manual_ext_discord.

## The tool

Open it from **Tools > Discord**. It docks at the side, next to the inspector.

@image html ext_discord_tool.png "The tool before an Application ID is set" width=340px

| Control | What it does |
|---|---|
| Status line | Where the connection is, such as `No Application ID` or `Signed in`, with a dot: green signed in, blue connected, orange otherwise |
| Plug button | Keeps Discord connected while no scene plays, press it again to disconnect |
| Arrow button | Signs in or out, the same as `discord.signIn()` and `signOut()` |
| **Details**, **State**, **Image** | Two lines of text and an image for a presence, Enter keeps what you typed |
| **Show on my profile** | Sends it, your friends can see it |
| **Clear** | Removes it |
| **Friends** | Names with a status dot, once signed in |

The box under the fields is a sketch of the two lines, not of Discord's real
layout. Check your profile in Discord for that.

Signing in from the tool signs **you** in, with your own Discord account, and the
token is saved in the project's saved folder. Sign out when you're done testing
if you share the computer.

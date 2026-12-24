@page editor_ext_steamworks The Steam tool

@tableofcontents

The extension adds a card to **Project Settings > Steamworks** for the setup, and a
tool that shows what Steam has for your account. It also adds a step to the
build.

## The settings card

@image html ext_steam_settings.svg "The SDK card (1) above the settings: App ID (2) and DRM (3)"

**Version** says which SDK is installed, and **Connection** who is signed in.
**Choose SDK zip** takes the file you downloaded from Valve, unpacks it into
`~/.toast/steamworks` and rebuilds the extension. A zip that isn't the Steamworks
SDK is refused and the old SDK stays. The same button says **Change SDK** once
there's one.

The SDK is per computer, not per project. Import it once and every project uses
it. @ref manual_ext_steamworks describes the settings under the card.

## The tool

Open it from **Tools > Steam**. It docks at the side, next to the Inspector.

While a scene plays it shows the game's own connection. With nothing playing it
says **Not connected**, and **Connect now** connects without starting the game. That
connection ends when you press the plug button or close the tool.

@image html ext_steam_tool.svg "The user and the App ID (1), the tabs (2) and the button that gives you an achievement (3)"

| Button at the top | What it does |
|---|---|
| Plug | Disconnects, when the tool made the connection |
| Round arrow | Sets every stat to its default and locks every achievement, after asking |

### Achievements

Each row has the icon and texts from the Steamworks site, plus the share of
players who have it. Hover over it for the API name, which is what your code
uses. The padlock gives it to your account, or takes it away.

### Stats

Steam has no way to list an app's stats, so the tab shows the ones the game has
used since it connected. To see another one, type its API name in **Add Stat**.
Change a value like in the Inspector: drag it or type in it.

@image html ext_steam_stats.svg "Two stats of Spacewar (1), and the field that adds one by its API name (2)"

### Lobby

The current lobby with its members, and the rich presence your friends see. It's
the quickest way to check that `steam.presence.set()` did what you wanted.

### Cloud

Whether files sync, how much of the quota is used, and every file with its size
and date.

\warning It's all real. Changes made here go to your own Steam account, the same as if the
game had made them.

## The build step

**Build project** has a step called **finish the Steam build**. In a release build with
**DRM in release builds** on, it turns the ownership check on in
`build/extensions`. It fails if the extension was built without the SDK, so you
can't upload a game that silently has no DRM. It also reminds you when the App ID
is still 480.

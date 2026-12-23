@page start_official_extensions Official extensions

The engine core doesn't read a gamepad, play a sound or catch a crash. These
extensions do. We write and maintain them, each one lives in its own repository,
and you add only the ones your game needs.

| Extension | What it does | Repository |
|---|---|---|
| @subpage start_ext_input | Actions bound to keyboard, mouse and gamepads, plus haptics | [toast-input](https://github.com/nullptr-studios/toast-input) |
| @subpage start_ext_fmod | FMOD Studio banks, events, buses, emitters and music | [toast-fmod](https://github.com/nullptr-studios/toast-fmod) |
| @subpage start_ext_curves | Curves as assets, for easing, tuning and paths | [toast-curves](https://github.com/nullptr-studios/toast-curves) |
| @subpage start_ext_discord | Discord presence, invites, friends, messages, lobbies and voice | [toast-discord](https://github.com/nullptr-studios/toast-discord) |
| @subpage start_ext_steamworks | Steam achievements, stats, cloud saves, overlay, lobbies and networking | [toast-steamworks](https://github.com/nullptr-studios/toast-steamworks) |
| @subpage start_ext_crash | A log entry, a stack and a dump when the game crashes | [toast-crash](https://github.com/nullptr-studios/toast-crash) |

toast-input needs toast-curves and brings it along by itself. None of them
needs a renderer.

To add one, open **Toast Engine > Extensions**, paste the repository's address into
the bar at the top and press the add button. The editor clones it, builds it and
loads it without a restart. @ref start_extensions walks through that page.

@image html ext_official_list.svg "A project with FMOD (1), Toast Crash, Toast Curves and Toast Input (2) on the Extensions page. Click a card to see its details"

Once one is running, @ref manual_official_extensions has the details of each, and
@ref editor_official_extensions covers the panels they add to the editor.

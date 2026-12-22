In-game menu and mod loader for TrackMania Nations ESWC, Sunrise and Original, and through TMLoader for Nations/United Forever. New: four of the plugins also run in OpenTMF, and player names show their letters instead of `?`.

## Install

- **With TM Horizon (easiest):** open the game's page in the launcher and switch Horizon Client on (or let it update).
- **By hand (ESWC, Sunrise, Original):** download the zip for your game, unpack it into the game folder (next to the exe) and run `Horizon-Install.cmd`. An existing `dinput8.dll` of another mod is kept and chained.
- **TMLoader (Forever):** add `https://cheatoskar.github.io/horizon-client/modloader/` in TMLoader > Settings > Servers, and TMLoader installs and updates Horizon Client itself. By hand: unpack `Horizon-Client-0.4.5-TMLoader.zip` so the folder `Horizon Host` sits next to TMLoader's other mod folders, then tick "Horizon Client" in your profile. Experimental.
- **OpenTMF:** install the plugins on OpenTMF's plugin page. You do not need any file from here.

## New in 0.4.5

- **Plugins for OpenTMF.** Input Display, WR Hunter, TMX Browser and Horizon Scripts run in OpenTMF 0.4.0 on Windows, Linux and Android.
- **Names with other letters.** Greek, Cyrillic, Hebrew, Thai, Japanese kana, symbols and "fancy" letters in player and map names. Chinese characters and Hangul are still missing.
- **Fix: switching a plugin off and on again.** WR Hunter and Horizon Scripts stayed on the old map if you had changed it in between.
- **Small windows:** the Start button of the first-start screen is always inside the window. Before, you could not get past that screen.
- **Fullscreen menu:** widgets no longer lie over it and take its clicks. Move them with *Layout* in the bar at the top.
- **Search bar** (TMNF, TMUF): it no longer stays on the loading screen when you start a map, a replay or a video export from its list.
- **Tabs keep their names** while their panel is open as a window.
- **Less memory** at a large UI scale.

Full list: [CHANGELOG.md](https://github.com/cheatoskar/horizon-client/blob/main/CHANGELOG.md).

## Files

| File | For |
|---|---|
| `Horizon-Client-0.4.5-ESWC.zip` | TrackMania Nations ESWC |
| `Horizon-Client-0.4.5-Sunrise.zip` | TrackMania Sunrise |
| `Horizon-Client-0.4.5-Original.zip` | TrackMania Original |
| `Horizon-Client-0.4.5-TMLoader.zip` | Nations/United Forever through TMLoader (experimental) |
| `input-display-0.3.2-*.zip`, `wr-hunter-0.2.4-*.zip`, `tmx-browser-0.3.1-*.zip`, `scripts-0.2.3-*.zip` | OpenTMF (Windows, Linux, Android); not for Horizon |
| `manifest.json` | every file with size and sha256 (TM Horizon) |
| `SHA256SUMS.txt` | checksums of the zips |

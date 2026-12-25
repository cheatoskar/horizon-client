In-game menu and mod loader for TrackMania Nations ESWC, Sunrise and Original, and through TMLoader for Nations/United Forever. New: Editor Tools, to copy, move, mirror and fill whole areas in the track editor.

## Install

- **With TM Horizon (easiest):** open the game's page in the launcher and switch Horizon Client on (or let it update).
- **By hand (ESWC, Sunrise, Original):** download the zip for your game, unpack it into the game folder (next to the exe) and run `Horizon-Install.cmd`. An existing `dinput8.dll` of another mod is kept and chained.
- **TMLoader (Forever):** add `https://cheatoskar.github.io/horizon-client/modloader/` in TMLoader > Settings > Servers, and TMLoader installs and updates Horizon Client itself. By hand: unpack `Horizon-Client-0.4.6-TMLoader.zip` so the folder `Horizon Host` sits next to TMLoader's other mod folders, then tick "Horizon Client" in your profile. Experimental.
- **OpenTMF:** install the plugins on OpenTMF's plugin page. You do not need any file from here.

## New in 0.4.6

- **Editor Tools (new plugin, all five games).** Mark an area in the track editor with two clicks, then cut, copy, paste, move, turn, mirror or fill it. With a preview, undo and a command line. It is off at first: open the menu with `Insert`, switch on *Editor Tools* and open the track editor. Save your track under a new name first, this is its first version.
- **Input Display:** no longer shown while you build in the track editor, only during a test drive.
- **4 GB of memory:** ESWC, Sunrise and Original also run with the 4 GB switch of TM Horizon 0.5.10.
- **Low memory:** Horizon Performance needs less of it, and the log says when the game runs out of memory or why a plugin crashed.

Full list: [CHANGELOG.md](https://github.com/cheatoskar/horizon-client/blob/main/CHANGELOG.md).

## Files

| File | For |
|---|---|
| `Horizon-Client-0.4.6-ESWC.zip` | TrackMania Nations ESWC |
| `Horizon-Client-0.4.6-Sunrise.zip` | TrackMania Sunrise |
| `Horizon-Client-0.4.6-Original.zip` | TrackMania Original |
| `Horizon-Client-0.4.6-TMLoader.zip` | Nations/United Forever through TMLoader (experimental) |
| `input-display-0.3.5-*.zip`, `wr-hunter-0.2.4-*.zip`, `tmx-browser-0.3.1-*.zip`, `scripts-0.2.3-*.zip` | OpenTMF (Windows, Linux, Android); not for Horizon |
| `manifest.json` | every file with size and sha256 (TM Horizon) |
| `SHA256SUMS.txt` | checksums of the zips |

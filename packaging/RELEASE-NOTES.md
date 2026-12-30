In-game menu and mod loader for TrackMania Nations ESWC, Sunrise and Original, and through TMLoader for Nations/United Forever. New: Editor Tools keep roads as roads and show the blocks you paste.

## Install

- **With TM Horizon (easiest):** open the game's page in the launcher and switch Horizon Client on (or let it update).
- **By hand (ESWC, Sunrise, Original):** download the zip for your game, unpack it into the game folder (next to the exe) and run `Horizon-Install.cmd`. An existing `dinput8.dll` of another mod is kept and chained.
- **TMLoader (Forever):** add `https://cheatoskar.github.io/horizon-client/modloader/` in TMLoader > Settings > Servers, and TMLoader installs and updates Horizon Client itself. By hand: unpack `Horizon-Client-0.4.7-TMLoader.zip` so the folder `Horizon Host` sits next to TMLoader's other mod folders, then tick "Horizon Client" in your profile. Experimental.
- **OpenTMF:** install the plugins on OpenTMF's plugin page. You do not need any file from here.

## New in 0.4.7

Editor Tools 0.5.8, for all five games:

- **Roads stay roads.** Copied, moved, turned or mirrored roads came out as single squares.
- **Cut takes everything.** It left parts of a road behind.
- **Turning stays in place.** An area turns around its middle, and the game's own turn key works while pasting.
- **You see what you paste.** The blocks hang at the cursor, and *Keep*, *Replace* and *Overlap* say what happens with blocks in the way.
- **No block at the cursor while you mark or paste.** It comes back afterwards.

Editor Tools are off at first: open the menu with `Insert`, switch on *Editor Tools* and open the track editor. Save your track under a new name first.

Full list: [CHANGELOG.md](https://github.com/cheatoskar/horizon-client/blob/main/CHANGELOG.md).

## Files

| File | For |
|---|---|
| `Horizon-Client-0.4.7-ESWC.zip` | TrackMania Nations ESWC |
| `Horizon-Client-0.4.7-Sunrise.zip` | TrackMania Sunrise |
| `Horizon-Client-0.4.7-Original.zip` | TrackMania Original |
| `Horizon-Client-0.4.7-TMLoader.zip` | Nations/United Forever through TMLoader (experimental) |
| `input-display-0.3.5-*.zip`, `wr-hunter-0.2.4-*.zip`, `tmx-browser-0.3.1-*.zip`, `scripts-0.2.3-*.zip` | OpenTMF (Windows, Linux, Android); not for Horizon |
| `manifest.json` | every file with size and sha256 (TM Horizon) |
| `SHA256SUMS.txt` | checksums of the zips |

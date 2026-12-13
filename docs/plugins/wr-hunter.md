# WR Hunter

Plugin id `wr-hunter`. ESWC, Sunrise, Original, TMNF and TMUF, online-ok, live toggle, off by default (switch it on in the menu; it loads right away). A LiveSplit-style split display: at every checkpoint it shows your time against your personal best and against a target, with gold sectors, a sum of best sectors and a history per map.

## What it does

- Shows the split at each checkpoint and the delta to your PB and to the chosen target. Colours as in TrackMania: blue = faster, red = slower (lighter when the gap shrinks or grows back, like LiveSplit), gold when you beat your best time for that sector. The compact view has a line with the latest checkpoint deltas, each in its colour (against the target if there is one, else the PB). Lines have a fixed width and long map names are cut, so the widget no longer grows across the screen at the finish.
- Keeps per map: personal best (with its splits), gold sectors (the best time of each sector over all your finished runs), sum of best, runs, resets, finishes, and the last 100 finished runs.
- A run with another number of splits than your PB (another route, laps) goes into the history only. It does not change PB or golds.
- After a new personal best (not the first finish) it can show a toast, "New personal best" with the time and the difference.
- A reset is counted when a new run starts while the previous one was already running (more than 0.5 s or with a checkpoint).

## Panels and settings

Panels (see `plugin-abi.md`, Panels):

- **Splits**: a HUD window, starts popped out and kept open. Compact or detailed.
- **History**: a tab on the plugin's page. The current map (PB, sum of best, runs, resets, finishes, gold sectors, the run list with time, "vs PB", respawns and date) and an "All maps" table (PB, runs, finishes).
- **Settings** (the plugin's own page, before the tabs):

| Label | Key | Default | What it does |
|---|---|---|---|
| Layout: Compact / Detailed | `Layout` (0/1) | Compact | One-line delta or a table of all splits with PB, target and sector columns |
| Sum of best | `ShowSob` | on | Shows the sum of your gold sectors |
| Runs and resets | `ShowResets` | on | Shows "Runs / Resets / Finishes" |
| PB toast | `PbToast` | on | A toast after a new personal best |
| Compare with: PB only / TMX record / Race ghost / Replay file | `Target` (0-3) | TMX record | What the second delta is measured against |
| Race the record | | | TMNF/TMUF only, shown when the TMX record replay of the map is cached: copies it to `Tracks\Replays\Downloaded\` in the user folder (`<map> - <driver>.Replay.Gbx`) and hands it to the game with the host's `play_map_file`, so the game shows its own "Play against / Watch" dialog. In a solo race the race is left first and the file is handed over once the main menu is back (15 s at most). Greyed out online, and with Competition Patch loaded outside the main menu |
| Reload | | | TMX record only: deletes the cached record replay and loads it again |
| Find replays | `TargetFile` | | Replay file only: lists your replays of this map (time and driver), click one to use it |
| Reset map stats, Delete / Keep | | | Deletes PB, golds and history of the loaded map after a second click |

"Race ghost" is only listed on TMNF and TMUF. In a narrow window (a pop-out, a 640x480 game window) the checkboxes wrap and the History run list drops the respawn column.

## In replays and videos (host 0.4.3)

- **TMNF, TMUF**: in a replay (Replays > View, the replay after a finish, the replay editor, a video being shot) Splits, Checkpoints, Respawns and No respawns follow the replay's ghost instead of hiding. The plugin reads the watched ghost the way Input Display does (the clip viewer or the replay editor, the followed ghost, its time +0x14), its checkpoint list (ghost +0x94, the finish last when it equals the ghost's race time +0xe8) and its recorded `Respawn` presses (the input events, as Input Display reads them). At the replay's time it builds a run (`wrh::replayRunAt`): the checkpoints passed by then, finished at the finish time, the respawns pressed by then. Splits compares that run with my PB and the target as in a race; the PB toast and the PB flash stay off. Respawns shows "Respawns -" when the replay has no `Respawn` action. While a replay's run is shown the widgets are registered without `HORIZON_PANEL_IN_RACE`; when it ends, with it again. No ghost, no checkpoint list, or a ghost whose list does not end at its race time: the widgets stay hidden as before.
- **ESWC, Sunrise, Original** (with host 0.4.3): the same, with the replay's clock from the game's own code and the ghost's checkpoint list at `CConstructionGhost` +0x88 (chunk 0x2401B00B, {count, items} of {time, score}, the finish last; `RaceTime` ESWC +0xcc, Sunrise/Original +0xc4), see [input-display.md](input-display.md). Respawns only from one-driver replays (the others keep no inputs there); with more ghosts "Respawns -". The host 0.4.3 reports a watched replay on Sunrise and Original as a replay (before: "Loading", where the widgets on a map stay hidden). Static analysis and fake memory only, not yet seen in my game.
- **Videos and photos**: Splits and the three run widgets have **Show in videos** on by default, TMX top off; **Show in photos** is off for all. In a video frame the plugin reads the replay once per frame (`video_frame()->serial`), so the widgets show the run at that frame.
- Not confirmed in my game yet: the ghost's checkpoint list in a replay and the `Respawn` action name are read with the offsets the race's ghosts use (tested on fake memory only).

## Where the times come from

| Game | Splits and finish | Map UID |
|---|---|---|
| ESWC, Sunrise, Original | the host's `CHECKPOINT`, `FINISH`, `RESPAWN` and `RACE_START` events | the event's UID when the map was started by the host; otherwise read from the engine's name table (see below) |
| TMNF, TMUF | read once a frame from the local player's checkpoint list (race state, race time, `CurCheckpoint`, the game's own list of checkpoint times); the `FINISH` event ends the run | same read, first guess at offset 0xdc of the challenge |

Members are looked up by class and member name through the host's reflection (`CTrackManiaRace`, `CGamePlayer`, `CTrackManiaPlayerInfo`, and on ESWC/Sunrise/Original `CConstructionRace`, `CConstructionPlayer`). A member that has no reflection name uses a fixed default offset (the checkpoint list on Forever is one of them) and every value is checked for plausibility before it is used. Where the list cannot be read, the splits are taken from the checkpoint counter when it moves.

The map UID is found without calling game code: the plugin finds `CMwId::GetString` in the exe by its byte pattern, takes the address of the engine's id name table from its instructions and reads the three ids (UID, environment, author) of the challenge by plain reads. If that fails, the map is kept under a local key (a hash of name and author time) and the settings page says "kept by name (UID unknown)". Without a UID there is no TMX record and replay files cannot be matched.

## What it never does

- No writes to game memory, no game function calls from the plugin, no hooks, no code patches, no change to your input. On Forever this is also the Competition Patch rule: nothing in the game's code is touched.
- No checkpoint positions, no line, nothing drawn in the world. Split times only. Allowed online.
- It does not go online itself. The TMX record comes through TM Horizon.

## The TMX record

With "TMX record" selected the plugin asks TM Horizon (`/v1/tmx/record` with the map UID, then `/v1/tmx/replay`), reads the checkpoint times out of the record replay and uses them as the target. TM Horizon must be running on the same PC and paired, see `docs/client-bridge.md`. Messages shown instead of a target: "Start TM Horizon for the TMX record.", "This map has no record on TMX.", "Map UID unknown: no TMX record.", "Record replay not available.", "This Horizon Host has no TM Horizon bridge." (host older than ABI 1.3), "TM Horizon connection is off.". Without TM Horizon the plugin still works against your PB.

## TMX top

The panel "TMX top" (a widget, on the left by default, movable in layout mode like the others) lists the five fastest TMX times of the map: rank, driver (colour codes removed), time, and a small play button per row. The last row, "You", shows my PB and the place it would have among the listed times ("#7", "#6+" when it is slower than all five and TMX has more, "-" without a PB). The list is asked from TM Horizon (`/v1/tmx/records`) once per map, when the panel is first drawn, and kept in `records\<uid>.top.json` for a day. "TMX top > Reload" on the module page asks again. Messages instead of the list: "Loading...", "No TMX times", "Launcher off" (it asks again by itself when TM Horizon connects), "No answer from TMX".

The play button downloads that replay (`records\top\<replay id>.Replay.Gbx`, once) and then does what "Race the record" does: on TMNF/TMUF it copies the file to `Tracks\Replays\Downloaded\` and hands it to the game, which shows its own "Play against / Watch" dialog (same guards: not online, with Competition Patch only in the main menu, a solo race is left first). On ESWC, Sunrise and Original the replay is saved to `GameData\Tracks\Replays\Downloaded\` and the host starts the race itself: it does what I do in the Replays menu (select the file, Ok, Play), so there is no "Play against / Watch" question. A solo race is left first, the other guards are the same. If the host cannot (an older host, or the game does not list the file) a toast says "Saved to Replays > Downloaded" and I open it there. With "Compare with: TMX record" the chosen replay also becomes the split target of that map. The panel shows times only: no line, no checkpoint display.

## Where data is stored

In the plugin's data folder `horizon\data\wr-hunter\`:

- `maps\<uid>.json`: stats of one map (PB, golds, runs). Maps without a UID use `maps\local-<hash>.json`.
- `records\<uid>.Replay.Gbx`: the downloaded TMX record replay, used as a cache. "Reload" deletes it.

Settings are in `horizon\settings\wr-hunter.json`. The replay picker reads your replay folder (`Tracks\Replays` in the user folder on Forever, `GameData\Tracks\Replays` in the game folder otherwise) with a worker thread, at most 4000 files.

## Known limits

- The reading of the local player's checkpoint list on TMNF/TMUF is written from the reflection tables and tested against fake game memory only. I have not confirmed it in the real game yet.
- The ESWC, Sunrise and Original map UID offset (the three ids in the challenge) was found by scanning, not from a reflection member, and is not confirmed in the game yet. If it is wrong, maps are kept by name.
- "Race ghost" reads the ghost list of the race with fixed offsets on TMNF/TMUF; also not confirmed in the game.
- A finish without a start the plugin saw (switched on during a run) is counted as a run but not as a reset.

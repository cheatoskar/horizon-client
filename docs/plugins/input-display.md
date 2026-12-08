# Input Display

Plugin id `input-display`. ESWC, Sunrise, Original, TMNF and TMUF, online-ok, live toggle, off by default (switch it on in the menu; it loads right away). A HUD window that shows steering, gas and brake as the car sees them, and where the game allows it the speed, gear and RPM.

## What it does

One panel, **Inputs** (HUD: starts popped out and kept open, see `plugin-abi.md`, Panels). The widget has no window background (`HORIZON_PANEL_NO_BACKGROUND`): with the menu closed only the widget itself is on screen, so it can sit bare in a corner; with the menu open or in layout mode its frame shows so it can be moved. The window is exactly as large as the style draws. The page header has a switch to show or hide it. While you drive it reads the local player's car once a frame and draws it in one of five styles:

- **Arrows** (default): four keys (up, left, down, right) that light up when the input passes the "Key at" threshold, with the speed below.
- **Controller**: the classic input display. Two steering triangles left and right, filled from the middle by the steering; gas above and brake below between them.
- **Bars**: a steering bar, brake and gas as vertical bars, the speed in the middle, and (with "Graph") a three-second trace of steer, gas and brake.
- **Wheel**: a steering wheel that turns with the steering, an RPM arc around it (with "RPM") and the speed below. Brake and gas bars at the sides only for analog pedals.
- **Minimal**: one line with the speed and three small bars.

Analog values are shown as they are (a pad stick or a pedal shows in between). An input counts as analog once it held a value in between for six frames in a row; until then it is on/off (keyboard, pad buttons) and is drawn steady: it stays on for 100 ms after it went off, so a value that drops to 0 for a frame does not make it flash. Outside a race nothing is drawn while the menu is closed; with the menu open the widget shows its shape dimmed with "Waiting for race". If the car's values cannot be read it says "No data".

**Replays (TMNF, TMUF, since 0.3.0).** While a replay plays (Replays > View, the replay after a finish, the replay editor, a video being shot) the widget shows the inputs of the car on screen, in time with the replay: forward, paused, slower and backwards in the replay editor too. With several ghosts it takes the one the game camera follows (otherwise the replay's own driver, otherwise the first ghost with inputs). A run of my own goes first: as long as I drive and have not finished, my car is shown. "Now" in the menu says "From replay" and the replay's time. A replay without input events (some old replays) says "No inputs in replay"; a clip without a ghost (an intro, the map editor's MediaTracker) shows nothing. A replay that stands still in the viewer (a menu over it) shows nothing after about three seconds and comes back when it moves; the replay editor may stand still. Needs the engine reflection (the class names); without it replays show nothing. The speed shows "-" there, gear and RPM stay off. ESWC, Sunrise and Original since 0.3.1: see below (only replays with one driver have inputs there).

## Settings

On the plugin's page, before the tabs:

| Label | Key | Default | What it does |
|---|---|---|---|
| Style: Arrows / Controller / Bars / Wheel / Minimal | `Style` (0 Bars, 1 Arrows, 2 Wheel, 3 Minimal, 4 Controller) | Arrows (0.1 settings: Bars) | The look |
| Size | `Size` | 1.0x (0.6x to 2.0x) | Scales the panel |
| Key at | `Threshold` | 0.20 (0.05 to 0.90) | Arrows style only: stick or pedal travel that lights a key |
| Speed | `ShowSpeed` | on | Shows the speed |
| mph | `Mph` | off | Speed in mph instead of km/h |
| Graph | `Graph` | off (0.1 settings: on) | Bars style only: the three-second trace |
| Gear | `Gear` | on | Shows "gear N" under the speed where the game gives it |
| RPM | `Rpm` | on | Wheel style only: the RPM arc where the game gives it |

Below the settings, "Now" lists the live values (Steer, Gas, Brake, Speed, Gear, RPM; "-" for a value the game does not give) and whether the pedals count as analog.

Settings saved by 0.1 (any of the keys above set): the old defaults Bars and Graph are written once for the keys never changed, so the look stays (`DefaultsV` = 2 marks that this ran).

## What is read per game

| Game | Steer, gas, brake | Speed | Gear, RPM |
|---|---|---|---|
| ESWC, Sunrise, Original | `CSceneToyVehicle` members `InputSteer`, `InputGas`, `InputBrake` by reflection name (defaults 0xc0, 0xb8, 0xbc if the name is missing) | not read: the engine has only a getter (`LocalCarSpeed`), no field. The panel shows "-". | not read: `CurGear` and `CurRPM` are getters only. Gear and RPM stay off. |
| TMNF, TMUF | the car's `InputSteer`, `InputGas`, `InputBrake` by name if the engine has them; else fixed offsets 0x58 (steer), 0x50 (gas), 0x54 (brake) from TMInterface's `SceneVehicleCar` layout | `CTrackManiaRace.CarSpeedDisplay` (km/h) by name, else offset 0x26c | fixed offsets: gear (int) 0x5c8, RPM (float) 0x5b8, taken from TMInterface's engine block |

Every value is checked before it is shown: steer within -1 to 1, gas and brake within 0 to 1, no NaN; gear 0 to 7; RPM 0 to 20000; speed below 2000. A value that fails the check is treated as not available. The player's car is found through the race object (`HORIZON_ENGINE_RACE`) and the local player's mobil.

### Replays (TMNF, TMUF)

A replay drives no car: the game moves the ghost from its recorded positions, and the car's input fields stay empty. The ghost in memory (`CGameCtnGhost`) still has the recorded input events, the same ones as chunk 0x03092019 of the `.Replay.Gbx` (what TMInterface's replay inputs come from), and the clip that plays it writes the ghost's current time every frame. Static RE of TMNF's exe (Ghidra, with its map symbols); the code bytes at each place are the same in TMUF's exe (checked by pattern), the class members come by reflection name where they have one (`client-common/replayinput.h`):

| What | Where |
|---|---|
| The replay watched from the menu, after a finish, or shot as video | `CTrackMania` +0x1c8: the `CGameCtnMediaClipViewer` (no member; `CTrackMania::UpdateGame` and `SwitchToEndRaceReplay` store it there, TMNF 0x0049da2c); its `ClipPlayer`. `ViewerStatus` (+0x28) is 0 while the replay plays: `UpdateGame` stays in its state while it is 0 (TMNF 0x0049a0cc, 0x0049a1ad) and releases the viewer and writes 0 to +0x1c8 once it is not 0 (TMNF 0x0049a0f2, 0x0049a248, 0x0049c185; `CmdBenchReplay` 0x004fec41); `SetViewerStatus` (0x00673750) stops the clip before it writes a value that is not 0. The plugin takes it only while `ViewerStatus` is 0 and the ghost's time moves (it stood still for 180 frames: not shown), so a viewer left set shows no frozen inputs |
| The replay editor | `CTrackMania.Editor` when it is a `CGameCtnMediaTracker`; its `MediaClipPlayer` |
| The ghosts of the clip | clip player +0x98 and +0xa4, {count, items} of `CGameCtnMediaBlockGhost` (`TracksUpdate`, TMNF 0x00693e20); each block's `Ghost` |
| The ghost's time now | ghost +0x14 (ms): `CGameCtnMediaBlockGhost::Update` (TMNF 0x00734fa0) writes clip time - (block start - `StartOffset`) there every frame and restores the ghost's state at it; 0 is the race start, like the ghost's samples |
| Which ghost the camera shows | clip player +0x18 -> +0x28 (camera set) -> +0x14, the followed mobil's id; ghost +0x90 its `CGameMobil`, `GameMobilId` (as TMVS finds the replay car) |
| The inputs | ghost `EventsDuration` + 4 (+0x110): `CInputEventsStore` (`CInputEventsStore::Archive`, TMNF 0x008f6b10). A ring {count, items, capacity, head}, 8 bytes per event {time, value (24 bits) with the action's index in the top byte}, the newest at `items[head]`; the action names are `CMwId`s at +0x2c, resolved with the engine's id table (the same as the map UID) |

Times are stored as race time + 100000 (the `_FakeIsRaceRunning` press; TMInterface's scripted runs are 0xffff ms later, the press tells). Checked on my replays: `#08WolfTraxx70K` (27.74, analog steering, 791 events) and `[FUA] Mini 50` TAS (16.53, keys): start press at 100000, `_FakeFinishLine` at 100000 + race time.

The car's values from the events follow the game's own rule (`CTrackManiaControlPlayerInput::UpdateVehicleStateFromInputs`, TMNF 0x004fe500, as rebuilt in TMNF-C): of the keys and the analog axis the newer one counts; analog steering is -value / 65536 (`Steer` +65536 is full left); analog gas (`Gas`) counts as full gas from 0.3 and full brake from -0.3, as in the game (so gas and brake are on/off in replays). Only the action names the exe knows count: TMNF's and TMUF's exes hold exactly `_FakeIsRaceRunning`, `_FakeFinishLine`, `Horn`, `Gas`, `Accelerate`, `Brake`, `Steer`, `SteerRight`, `SteerLeft` (TMNF 0x00b3d540). `_FakeDontInverseAxis`, `AccelerateReal` and `BrakeReal` (later games' names) are in neither exe, so the game ignores them in a replay, and so does the plugin (0.3.0 had turned the steering and gas for `_FakeDontInverseAxis`; wrong).

Log (one line per change, `[input-display]`): `replay: ghost found (clip viewer, at x s), its time does not move ...` (found, waiting for the replay to move), `replay: plays (clip viewer|replay editor), ghost found at x s: its inputs shown (n events)` or `... no inputs read from it`, `replay: the clip viewer is done (ViewerStatus n): nothing shown`, `replay: a clip plays without a ghost ...`, `replay: none plays`. With the first replay also `replay inputs: id table found`.

Cost: the events are read once per ghost (again when the store's items, count or head change; after a failed read again after 60 frames), 8 bytes each in memory, sorted per action; each frame a binary search per action. The exe is searched for the id table only when a replay first plays, not at game start. A failed allocation gives no inputs, never an exception into the game.

### In videos and photos (host 0.4.3)

The widget is drawn into TMVS's video export (the MP4 and the game's own AVI) by default: its option **Show in videos** (right-click on the widget, on by default) and **Show in photos** (off by default). The host draws it into each frame of the video in an ImGui context of its own (`HORIZON_PANEL_VIDEO`, ABI 1.13, `plugin-abi.md`). For each video frame the plugin reads the replay again (once per frame, `video_frame()->serial`) and filters the keys on the video's clock instead of the wall clock, so the steady 100 ms of a key press are 100 ms of video even though the export renders slower. A new export (its clock goes back) starts from nothing. On ESWC, Sunrise and Original the same, with the replay's clock described below.

### Replays on ESWC, Sunrise, Original (0.3.1)

While a replay with one driver plays (Replays > View, the replay editor, a video being shot), the widget shows its inputs in time with the replay, as on TMNF. A replay with more than one ghost has no inputs in these games (below): the widget says "No inputs: several ghosts". The games' own Autosaves (`Replays\Autosaves\<login>_<map>.Replay.Gbx`) never keep inputs: the widget says "Replay saved without inputs". Replays saved with "Save replay" or by Autosave & Login-Fix (`My Replays`) have them. Each time a replay starts, the log says where the inputs came from ("from the replay record's input store <address> +0x70") or why there are none (EventsDuration 0, the number of ghosts, or the store's header when it does not read). Needs the engine reflection and an exe I have read (ESWC 1.80, the Sunrise repack, Original with Online Patch v2, by their PE timestamps); the replay's clock is taken from the game's own code and checked byte for byte, otherwise replays show nothing. Static RE of the three exes (no game run), tested on fake memory, not yet in my game:

| What | Where |
|---|---|
| The inputs of a replay | on the replay record, not on a ghost: `CConstructionReplayRecord` (reflection name in Original; `EventsDuration` there +0x64), chunk 0x2403F00D reads `EventsDuration` and, when it is not 0, the input store right behind it: ESWC +0x6c / +0x70 (chunk handler 0x0068a04b), Sunrise and Original +0x64 / +0x68 (0x007a9cdb, 0x007a8a5b) |
| The input store | the same layout as TMNF's `CInputEventsStore` (its archive ESWC 0x00461e40, Sunrise 0x0049d1d0, Original 0x0049d170, the same code as TMNF 0x008f6b10): ring {count, items, capacity, head}, 8-byte events {time, value 24 bits, action index in the top byte}, the action ids at +0x2c {count, items} |
| Event times | race time + 100000: the function `now - start + 0x186a0` (ESWC 0x0071b990, Sunrise 0x00839420, Original 0x00837790). No `_FakeIsRaceRunning`/`_FakeFinishLine` markers: the names are not in these exes. My replays from all three: names `Steer`, `SteerLeft`, `SteerRight`, `Accelerate`, `Brake`, `Respawn`, `Horn`; `Steer` +-65536, keys 0/1 |
| Replays without inputs | the games' own Autosaves are written with `EventsDuration` 0 and no events. My check on 2026-12-08 (bodies unpacked, every replay of my installs): all 28 ESWC, 6 Sunrise and 24 Original Autosaves have `EventsDuration` 0, every one-ghost `My Replays` file has inputs. My test that day watched `A-0` (only an Autosave exists) twice and `A-1`: "no inputs read from it" each time, while the replay right after a finish (the record in memory, 782 events) showed them |
| During playback | the game never reads the inputs while a replay plays. The ghost tick's body (ESWC 0x009e3190, Sunrise 0x005212c0, Original 0x00520d60, the same code) passes two samples from ghost +0x44 to the `ReplayMobil`'s vtable +0x124 (ESWC `CSceneToyVehicle` 0x00615470), which sets the car's look from them (vehicle +0xe0..+0xf0 or +0x178..+0x188 and the front wheels' angle), not `InputSteer`/`InputGas`/`InputBrake`. The sample writer (0x00615050, from vehicle +0xe0) shows the same fields. Only validation reads the inputs (re-sim 0x006d5990). So a replay without inputs has nothing to read; steering could at most be guessed from the front wheels' angle (not done: not the input, and untested) |
| One driver only | merging a replay with more than one ghost sets `EventsDuration` to 0 (ESWC 0x0068bf82): only a one-ghost replay has inputs |
| The watched replay | ESWC: the app's merged replay +0x144, played by the clip viewer at +0x128 (class 0x2408a000); the replay record's clip (+0x20, built at 0x0068c6e0) has one ghost block per ghost (class 0x24062000, its ghost at +0x40). Sunrise and Original: the merged replay at +0x130; where their viewer is, is not known |

| The time shown | not written anywhere: the ghost computes it every tick. `CGameGhost`'s replay start (ESWC 0x009e3590) keeps a core callback at ghost +0x5c (an object with the function at +0x1c and the ghost at +0x20), the start of its clock at +0x60 (0 from the media track; -1: taken at the first tick) and its `ReplayMobil` at +0x64. The replay tick (ESWC 0x009e3140, Sunrise 0x00521270, Original 0x00520d10) reads `now` from the core (ESWC global 0x00c961a8, Sunrise 0x00b8b4f8, Original 0x00b86758): a MediaTracker Time block's timer at core +0x14 while one runs, else the game timer at core +0xa8 (ESWC) / +0xb0 (Sunrise, Original), its time at +0x14. The sample shown is at `(now - ghost+0x60) / SavedPeriod`: that difference is the race time shown. The plugin reads the core global and the timer offset out of the tick's code bytes and checks the bytes of `now` (`lea eax,[ecx+14h]; ret`) |
| Which ghost | a ghost of the app's replay record (`CConstructionGame.ReplayRecord`: ESWC +0x144, Sunrise/Original +0x130; its `Ghosts` ESWC +0x48, Sunrise/Original +0x40) that replays: its callback object holds the replay tick and itself (a ghost that records, my own run, holds another function, ESWC 0x009e30c0; the ghost's stop, ESWC 0x009e36e0, clears +0x5c and +0x64). In the replay editor (`CConstructionEditorReplay`) its `GhostRefIndex` ghost first |

As on TMNF the viewer counts once the time moved and no longer after it stood still for about three seconds; the replay editor may stand still. A run of my own goes first. The event times are lined up from 100000 (these exes have no start marker).

## What it never does

No writes to game memory, no change to your input, no hooks, no code patches, no game function calls. Reads are guarded, a bad address gives "-" and not a crash. This is also the Competition Patch rule on Forever. It does not use the TM Horizon bridge and sends nothing anywhere.

## Where data is stored

Only the settings above, in `horizon\settings\input-display.json`. No data folder use.

## Known limits

- The Forever car offsets (steer, gas, brake, gear, RPM, and the fallback speed offset) come from TMInterface's layout and are only checked for plausibility in my tests against fake game memory. I have not confirmed them in the real game yet. If they are wrong the panel says it cannot read the car (the plausibility check rejects most garbage, but not all of it).
- ESWC, Sunrise and Original have no speed, gear or RPM here, only steer, gas and brake. The values exist in the engine only as getters, and the plugin does not call game code.
- The RPM arc is scaled to a fixed 11000 RPM.
- Replays: the addresses above come from static analysis and my fake-memory tests; tested in my game on 2026-12-06 (Replays > View). The steering sign (`Steer` +65536 = left) follows ForeverValidator and TMNF-C (measured against the game there), not my own capture. ESWC, Sunrise, Original: replays from static analysis and fake memory only, not yet seen in my game; only one-driver replays have inputs. No speed in replays (the ghost has no speed field the plugin reads).

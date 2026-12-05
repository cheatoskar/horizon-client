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

**Replays (TMNF, TMUF, since 0.3.0).** While a replay plays (Replays > View, the replay after a finish, the replay editor, a video being shot) the widget shows the inputs of the car on screen, in time with the replay: forward, paused, slower and backwards in the replay editor too. With several ghosts it takes the one the game camera follows (otherwise the replay's own driver, otherwise the first ghost with inputs). A run of my own goes first: as long as I drive and have not finished, my car is shown. "Now" in the menu says "From replay" and the replay's time. A replay without input events (some old replays) says "No inputs in replay"; a clip without a ghost (an intro, the map editor's MediaTracker) shows nothing. A replay that stands still in the viewer (a menu over it) shows nothing after about three seconds and comes back when it moves; the replay editor may stand still. Needs the engine reflection (the class names); without it replays show nothing. The speed shows "-" there, gear and RPM stay off. ESWC, Sunrise and Original: not in replays (their replays keep the inputs in another form; not done).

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
| The replay watched from the menu, after a finish, or shot as video | `CTrackMania` +0x1c8: the `CGameCtnMediaClipViewer` (no member; `CTrackMania::UpdateGame` and `SwitchToEndRaceReplay` store it there, TMNF 0x0049da2c); its `ClipPlayer`. `UpdateGame` waits while the viewer's `ViewerStatus` (+0x28) is not 0, then releases it and writes 0 to +0x1c8 (TMNF 0x0049a0f2, 0x0049a248, 0x0049c185; `CmdBenchReplay` 0x004fec41). The plugin takes it only while `ViewerStatus` is not 0 and the ghost's time moves (it stood still for 180 frames: not shown), so a viewer left set shows no frozen inputs |
| The replay editor | `CTrackMania.Editor` when it is a `CGameCtnMediaTracker`; its `MediaClipPlayer` |
| The ghosts of the clip | clip player +0x98 and +0xa4, {count, items} of `CGameCtnMediaBlockGhost` (`TracksUpdate`, TMNF 0x00693e20); each block's `Ghost` |
| The ghost's time now | ghost +0x14 (ms): `CGameCtnMediaBlockGhost::Update` (TMNF 0x00734fa0) writes clip time - (block start - `StartOffset`) there every frame and restores the ghost's state at it; 0 is the race start, like the ghost's samples |
| Which ghost the camera shows | clip player +0x18 -> +0x28 (camera set) -> +0x14, the followed mobil's id; ghost +0x90 its `CGameMobil`, `GameMobilId` (as TMVS finds the replay car) |
| The inputs | ghost `EventsDuration` + 4 (+0x110): `CInputEventsStore` (`CInputEventsStore::Archive`, TMNF 0x008f6b10). A ring {count, items, capacity, head}, 8 bytes per event {time, value (24 bits) with the action's index in the top byte}, the newest at `items[head]`; the action names are `CMwId`s at +0x2c, resolved with the engine's id table (the same as the map UID) |

Times are stored as race time + 100000 (the `_FakeIsRaceRunning` press; TMInterface's scripted runs are 0xffff ms later, the press tells). Checked on my replays: `#08WolfTraxx70K` (27.74, analog steering, 791 events) and `[FUA] Mini 50` TAS (16.53, keys): start press at 100000, `_FakeFinishLine` at 100000 + race time.

The car's values from the events follow the game's own rule (`CTrackManiaControlPlayerInput::UpdateVehicleStateFromInputs`, TMNF 0x004fe500, as rebuilt in TMNF-C): of the keys and the analog axis the newer one counts; analog steering is -value / 65536 (`Steer` +65536 is full left); analog gas (`Gas`) counts as full gas from 0.3 and full brake from -0.3, as in the game (so gas and brake are on/off in replays). Only the action names the exe knows count: TMNF's and TMUF's exes hold exactly `_FakeIsRaceRunning`, `_FakeFinishLine`, `Horn`, `Gas`, `Accelerate`, `Brake`, `Steer`, `SteerRight`, `SteerLeft` (TMNF 0x00b3d540). `_FakeDontInverseAxis`, `AccelerateReal` and `BrakeReal` (later games' names) are in neither exe, so the game ignores them in a replay, and so does the plugin (0.3.0 had turned the steering and gas for `_FakeDontInverseAxis`; wrong).

Cost: the events are read once per ghost (again when the store's items, count or head change; after a failed read again after 60 frames), 8 bytes each in memory, sorted per action; each frame a binary search per action. The exe is searched for the id table only when a replay first plays, not at game start. A failed allocation gives no inputs, never an exception into the game.

## What it never does

No writes to game memory, no change to your input, no hooks, no code patches, no game function calls. Reads are guarded, a bad address gives "-" and not a crash. This is also the Competition Patch rule on Forever. It does not use the TM Horizon bridge and sends nothing anywhere.

## Where data is stored

Only the settings above, in `horizon\settings\input-display.json`. No data folder use.

## Known limits

- The Forever car offsets (steer, gas, brake, gear, RPM, and the fallback speed offset) come from TMInterface's layout and are only checked for plausibility in my tests against fake game memory. I have not confirmed them in the real game yet. If they are wrong the panel says it cannot read the car (the plausibility check rejects most garbage, but not all of it).
- ESWC, Sunrise and Original have no speed, gear or RPM here, only steer, gas and brake. The values exist in the engine only as getters, and the plugin does not call game code.
- The RPM arc is scaled to a fixed 11000 RPM.
- Replays: the addresses above come from static analysis and my fake-memory tests; not run in the game yet. The steering sign (`Steer` +65536 = left) follows ForeverValidator and TMNF-C (measured against the game there), not my own capture. Replays only on TMNF/TMUF. No speed in replays (the ghost has no speed field the plugin reads).

# Horizon plugins on OpenTMF (`horizon_on_opentmf.h`)

OpenTMF (the Rust TMNF/TMUF) loads native plugins through its own ABI, `opentmf_plugin.h` (ABI 1.1, OpenTMF commit
ca9ba34; the adapter needs ABI 1.0). It is close to `horizon_plugin.h` on purpose. This header lets a plugin written for Horizon
build as an OpenTMF plugin without changing its code: it builds a `HorizonHostApi` (ABI 1.13) on top of OpenTMF's
table and exports `otmf_plugin_info` / `otmf_plugin_init`.

## Use

In one file of the plugin (or a new one next to it):

```cpp
#include "imgui.h"                  // if the plugin draws: turns on OpenTMF's ImGui layout check
#define HZOT_DRAW_MENU              // one line per optional Horizon export the plugin has
#define HZOT_DRAW_OVERLAY
#define HZOT_ON_EVENT
#define HZOT_SET_ENABLED
#define HZOT_EXTRA_CAPS OTMF_CAP_NETWORK   // optional: OpenTMF capabilities without a Horizon bit
#define HORIZON_ON_OPENTMF_IMPLEMENTATION
#include "horizon_on_opentmf.h"
```

Build with `-DHORIZON_EXPORT= -DOTMF_PLUGIN_BUILD`, `opentmf_plugin.h`/`opentmf_imgui.h` and `include/` on the
include path, and OpenTMF's ELF flags on Linux/Android (`-fvisibility=hidden`, `-Wl,--exclude-libs,ALL`,
`-Wl,-Bsymbolic`, static libc++). The `HZOT_*` lines are needed because C++ cannot ask whether a function exists;
the adapter logs a warning when the plugin's caps say it has one that is not listed.

`hzot::host()` and `hzot::plugin()` give OpenTMF's own table for what Horizon does not have (car state, ghosts,
checkpoint times, HTTP, shader parameters, `subscribe_ex`, `current_view`).

## What maps

| Horizon | OpenTMF | How |
|---|---|---|
| `HorizonPlugin_Info` | `otmf_plugin_info` | id, name, version, author, description, flags as they are; caps: MENU, OVERLAY, GAME_EVENTS, GAME_CONTROL 1:1; any UI plugin also gets `OTMF_CAP_OVERLAY` (panels and toasts need it there); `games` is dropped (plugin.json decides) |
| `HorizonPlugin_Init/Shutdown/DrawMenu/DrawOverlay/OnEvent/SetEnabled` | `OtmfPluginCallbacks` | through `otmf_fill_callbacks`; every call guarded |
| events | `on_event` | same numbers; the first 13 fields are the same; `map` converted (`HorizonMapInfo` = the start of `OtmfMapInfo`); `engine_*` NULL |
| results, game states, play modes, panel flags, toast kinds, host flags, themes, log levels, video kinds, variants | | same values (checked with `static_assert`: a change on either side stops the build) |
| `log` (printf style) | `log` (one line) | formatted in the plugin (2 KiB per line) |
| settings, `data_folder` | same | `get_string` returns what Horizon returns (the length written, not the full length); `data_folder` with backslashes and a trailing one on Windows |
| `data_folder_w` | none | made from `data_folder` (UTF-8 to UTF-16/32) |
| `imgui_context/version/allocators` | same | `horizon_imgui_attach` works unchanged; the adapter runs `otmf_imgui_attach` first and, on a layout mismatch, makes the plugin's attach fail (no UI, plugin still runs) |
| `style` | `style` | `HorizonStyle` = `OtmfStyle` up to `card` (checked field by field); `menu_blur` 64-bit id into `void*` |
| `ui_metrics`, `video_frame` | same | prefix copy (same layout) |
| `game_info` | `game_info` | `game` = 0x20 (`OTMF_GAME_OPENTMF`, override with `HZOT_GAME_ID`), `variant`, folders, language; `exe_*` empty or 0, `loader` 0 |
| hotkeys, `subscribe`, `post_replay_saved`, `play_map_file`, `return_to_menu`, `save_replay`, `get_game_state`, `is_online`, `actions_allowed`, `run_on_game_thread`, `menu_open`, `request_restart_note`, textures, panels, `set_host_flag`, `host_flags`, `open_page`, `notify`, `suspend_widgets`, `select_panel` | same names | direct; callbacks (hotkeys, panel draws, queued calls) go through a guard |

Switching a plugin off and on (`LIVE_TOGGLE`) is where the two hosts differ most. OpenTMF drops everything that falls due
while a plugin is off: queued `run_on_game_thread` calls and the callbacks of `http_request` never run, and events are not
repeated when it is on again. The adapter evens that out, so it always registers `set_enabled`:

- queued calls wait in a list of the adapter's own: what is left runs right after `SetEnabled(0)`, what was queued while
  the plugin was off runs before `SetEnabled(1)`, the rest before `Shutdown`;
- after `SetEnabled(1)` the plugin gets the events it missed and subscribed to: GAME_STATE, and MAP_LOADED (another map
  than the last one) or MENU_ENTERED. A Horizon host does the same from 0.4.5 on (before, it sent nothing here);
- a plugin that calls `http_request` itself has to end its open requests in `SetEnabled(0)` (WR Hunter: `tmxDirectPause`).
  Late workers: `http_cancel_all` only reaches requests that are in the host already (`Net::stop` in TMX Browser repeats it).

`hzot::touch()` says whether the player uses fingers (`OtmfUiMetrics.touch`), for larger click areas.

Guard: a C++ exception in any call into the plugin is caught, logged ("stopped: a panel failed (...)"), shown as
an error toast, and the plugin gets no more calls until it is loaded again. The adapter also calls OpenTMF's
`disable_self(plugin, reason)` (ABI v1, OpenTMF 33c27b9), so the host lists the plugin as failed and stops calling it
(only `shutdown` at exit). A host table that ends before that entry, or leaves it NULL, gets no call; the adapter's own
stop is the fallback.

## What does not map

| Horizon | On OpenTMF | Who it hits |
|---|---|---|
| `engine_pointer`, `reflect_offset`, `reflect_method`, `HorizonEvent.engine_*` | NULL / -1 | everything that reads the game's memory: Node Explorer, eswc-autosave, performance. The scripts plugin, WR Hunter and Input Display use OpenTMF's typed data instead (section above). |
| `device`, `set_device_callbacks`, `HORIZON_CAP_DEVICE` | NULL / no-op, logged | TMVS and other renderers (OpenTMF does not hand out its GPU device; its shader section is the way); performance; TMX Browser only uses it to find the game window. |
| `bridge_request`, `bridge_state` | `NOT_SUPPORTED` / `BRIDGE_OFF` | TMX Upload's switch for TM Horizon (not built on OpenTMF, see below). WR Hunter and TMX Browser use `http_request` instead (section above). |
| `HORIZON_HOST_FLAG_COMPETITION_PATCH` | never set | nothing to do: there is no Competition Patch on OpenTMF. |
| `is_pb` | OpenTMF: better than the profile's record; Horizon: better in this session | plugins that count session bests. |
| play modes 5 (hot seat) and 6 (split screen) | passed on as they are | plugins that compare with `HORIZON_MODE_SOLO` treat them as "not solo". Players 1-3 of a split screen are not sent (the adapter uses `subscribe`, player 0). |
| `game_info()->game` | 0x20 | plugins that switch on `HORIZON_GAME_TMNF`/`TMUF` need a case for it (or `HZOT_GAME_ID`). |
| Windows calls in the plugin itself (`localtime_s`, `getenv_s`, `_wfopen`, Win32) | not the adapter's job | the sample and the plugins not in the section above need portable code before they build for Linux/Android. |
| ImGui stack repair after an exception | not done by the adapter | the adapter stops the plugin, but a throw between `Begin` and `End` leaves ImGui's stacks open: OpenTMF's host has to repair them around plugin calls like Horizon's `imguiGuardedCall` does. |
| `HorizonPlugin_*` export names | not exported | a Horizon host would not find the library: one build per host. |

## Horizon Client's plugins on OpenTMF (`plugins/`)

`plugins/CMakeLists.txt` builds five Horizon Client plugins as OpenTMF plugins, from the same sources as the Horizon
builds: what reads the game sits behind a small interface per plugin, with a Horizon implementation (the old code,
moved, unchanged) and an OpenTMF one. `build_opentmf.cmd` builds Windows x64 (MSVC, with tests) and Android arm64
(NDK, compile and link only). OpenTMF's `plugin.json` of each is in `plugins/<id>/opentmf/`.

| Plugin | OpenTMF side | Not on OpenTMF |
|---|---|---|
| `scripts` | scripts folder from `game_info()->scripts_folder`, `Game::CurrentRace()` from `get_car_state` / `get_checkpoint_times` (`src/opentmf/race_opentmf.cpp`), `Reflection::`/`Nod` answer "not available in OpenTMF" (`src/opentmf/api_reflection_none.cpp`), game name `opentmf`, `#if OPENTMF` | Reflection; "open folder" buttons off Windows; the SEH guard (`__try`) only with MSVC, clang builds catch C++ exceptions only |
| `input-display` | `get_car_state(OTMF_CAR_FOLLOWED)`: steer, gas, brake as the physics got them, speed, gear, rpm, live and in replays (`source_opentmf.cpp`) | the replay editor's time line |
| `wr-hunter` | splits from `get_checkpoint_times(0)`, ghosts from `get_ghost`, replays from `OTMF_CAR_REPLAY`, map UID from the event; TMX record, top list and replays straight from `tmnf.exchange`/`tmuf.exchange` with `http_request` (`src/tmx_direct.cpp` answers the bridge's paths with the launcher's JSON); Race the record with `OTMF_PLAY_AGAINST`, ghosts with `OTMF_PLAY_ADD_GHOST` (`src/game_opentmf.cpp`) | respawn times of a watched replay before the plugin saw them |
| `tmx-upload` | queue, rules, pairing, the page and the request handler `handle()` as in Horizon; REPLAY_SAVED, FINISH and `save_replay` through the adapter; files through `std::filesystem` (`tmx_upload.cpp` `#ifdef HZ_OPENTMF`) | **the bridge itself**: no listen socket, no port probe, no look at TM Horizon's handover port, no upload switch for TM Horizon. The page says "Uploader: not available in OpenTMF yet". Needs a decision on OpenTMF's side, see below |
| `tmx-browser` | requests through `http_request_sync` on its worker threads (pictures on `OTMF_HTTP_LANE_MEDIA`), pictures as host textures, maps saved to `<user>/Tracks/Challenges/Downloaded/_Horizon/` and started with `play_map_file` (no tmtp link) | none known |

Where the OpenTMF ABI does not allow the Horizon code word for word, the difference is listed here with the Horizon line:

- `input-display`: Horizon declares only `HORIZON_CAP_MENU | HORIZON_CAP_OVERLAY` (`plugins/input-display/input_display.cpp:473`) because it reads the game's memory. OpenTMF grants `read-game` only together with `OTMF_CAP_GAME_EVENTS` in the info caps, so `get_car_state` answers `OTMF_ERR_PERMISSION` without it: `plugins/input-display/opentmf_main.cpp` adds the bit with `HZOT_EXTRA_CAPS` (no `on_event` is needed). The fake host now answers `OTMF_ERR_PERMISSION` the same way, so a missing cap fails the test.
- `wr-hunter`, `scripts`: `OTMF_CAR_RUNNING` is set in the countdown too (race time 0). Both take that as "not started", as Horizon's `RaceState` 0; WR Hunter would otherwise miss resets before the first checkpoint.
- `wr-hunter`, `tmx-browser`: `game_info()->user_folder` is empty on a phone without a copied `TrackMania` folder. Replays and maps are then started from the plugin's data folder (`play_map_file` allows it). Saved maps there do not show up in OpenTMF's own track list.
- `wr-hunter`: "Replay file" also looks in OpenTMF's own replays, `<data>/replays/` (next to `game_info()->plugins_folder`; the folder is not part of the ABI, a missing one is skipped).
- `tmx-upload`: **not shipped on OpenTMF at the start** (decision 21.12.2026: no TMX upload from OpenTMF until TMX has said yes to its replays). It is not built by default; `-DHZOT_TMX_UPLOAD=ON` builds it and its fake-host test. **No server on OpenTMF.** Horizon's plugin opens a listen socket on 127.0.0.1:27311-27315 (`plugins/tmx-upload/tmx_upload.cpp:633-785`, `bindFirst`/`serveLoop`/`supervisor`), probes the ports for another bridge, asks TM Horizon's handover port 27321-27325 as a client (`askHorizon`, `horizonLoop`) and sends an upload switch through `bridge_request` (`syncTick`, lines 794-1087). OpenTMF has no rule that lets a plugin listen on loopback: its PLUGIN-API says "Loopback-Server (TMX Upload): nicht in v1 (OFFEN-8)" (4.4) and "TMX Upload: nicht in v1 (OFFEN-22)" (4.5), `http_request` is https to the hosts in `plugin.json` only and refuses private and loopback addresses (6.9), and "Rechte sind eine Zusage, keine Sandbox" (6.7) for native plugins, so a plugin could call `socket()` itself; nothing allows it, nothing forbids it, and the `permissions` list has no entry for it. It is not done. All of this is behind `#ifndef HZ_OPENTMF` (`tmx_upload.cpp:633-785` and `794-1087`); `startBridge()` sets `Mode::NoServer` and logs "bridge: not started, OpenTMF has no local server for plugins" (lines 1087-1101). The status line (`tmx_upload.cpp:1294`) and its tooltip (`:1467`) say so. What stays: the queue and the rules (REPLAY_SAVED after a local FINISH, the TMX copy wins, last 20, `verified` from the map UID), "Upload last" (with `save_replay`; the fake host answers WRONG_STATE, the fallback offers the queued file), the pairing question and keys in the settings, and `handle()` (ping, pair, hello, next, file, result), so the day OpenTMF has a server only the socket layer is missing. The pairing prompt and the keys never come up without a server. `plugin.json` asks for `ui`, `settings`, `read-game`, `game-control` (`save_replay`), not `network`.
- `tmx-upload`, other: `HZOT_EXTRA_CAPS OTMF_CAP_GAME_CONTROL` (`plugins/tmx-upload/opentmf_main.cpp`) because OpenTMF grants `save_replay` only with that cap and `game-control` (Horizon's caps are MENU, OVERLAY, GAME_EVENTS only, `tmx_upload.cpp:1325`); `GetTickCount`/`rand_s`/`_wfopen`/`localtime_s`/`_snprintf_s` replaced for the OpenTMF build (`tickMs()`, `std::random_device`, `std::filesystem`, `localtime`, `snprintf` shims, `tmx_upload.cpp:41-68,175-216,279-284,578-582,1508-1515`); a test-only export `HorizonPlugin_TestRequest` (`:1632-1655`) runs `handle()`. The Horizon build is the same code (checked: x86 `/W4 /WX`, `tests\build_fake_host.cmd` passes, including the three real-HTTP tmx-upload runs).
- fake host (`tests/fake_otmf_host.cpp`): `run_on_game_thread` now queues the call and runs it at the end of a frame, a hook call or before shutdown instead of calling it at once, as OpenTMF's PLUGIN-API 6.3 describes it. The immediate call hid nothing so far, but tmx-upload calls it with its own lock held (pairing, `handle()`), which deadlocks when the callback runs inside the call.

The tests (`otmf_<id>_test`) link each plugin's sources with the fake host (`tests/fake_otmf_host.cpp`): sample race
data (a car, checkpoint times, two ghosts), canned TMX answers (`plugins/tmx-browser/tests/fake_tmx.h` for the
browser), frames drawn with all panels, and checks of what each plugin read, asked and drew. The fake host also switches the plugin
off and on the way OpenTMF does (callbacks and queued calls dropped, requests cancelled), can hold HTTP answers back, and
refuses settings calls from other threads.

Linux x64 (gcc 13, Ubuntu 24.04 WSL2): `cmake -S sdk/opentmf/plugins -B b -G Ninja -DCMAKE_BUILD_TYPE=Release`,
`cmake --build b`, `ctest --test-dir b`: all five libraries build with `-Wall -Wextra -Werror` and the five fake-host
tests pass. One change for it: `plugins/tmx-browser/src/tmx_browser.cpp:6-7`, a comment line ended in a backslash
(`-Werror=comment` under gcc), reworded. `plugins/CMakeLists.txt` passes `otmf_exports.map` as linker version script on
ELF, so only `otmf_plugin_info` and `otmf_plugin_init` are exported (before, std::thread typeinfo of the worker threads
leaked out of `libtmx-browser.so` and `libwr-hunter.so`). The plugins' HTTP goes through the host (`http_request_sync`
in `tmx_net.cpp:328-340`, `http_request` in `tmx_direct.cpp:200`); WinHTTP is only in the Horizon path.
The crash of `otmf_scripts_test` with clang (-O1 and up) at engine start is fixed (2026-12-21, "The clang crash" below);
the Linux plugins can be built with gcc or clang.

## Test

`tests/` builds the adapter against copies of OpenTMF's headers (`tests/opentmf/`, source commit in `SOURCE.txt`)
with a fake OpenTMF host:

- `hzot_portable_test`: a portable plugin through every mapped part (events, panel, toast, hotkey, style, game info,
  settings, the guard after an exception). Runs on Windows x64; compiles and links for Android arm64 and x86_64
  (NDK clang).
- `hzot_sample_test`: `plugins/sample/sample.cpp` unchanged. MSVC x64 only (the sample uses `localtime_s`).

```
cmake -S sdk/opentmf/tests -B build/hzot -G Ninja && cmake --build build/hzot && ctest --test-dir build/hzot
```

## Horizon Scripts on 64-bit

AngelScript 2.38.0 needs one assembler file per target for its native calls (C++ functions called from scripts).
Both assembler files are now in `third_party/angelscript/source/`, unchanged from the official SDK zip, and
`third_party/angelscript/CMakeLists.txt` picks them:

| Target | AngelScript config | File |
|---|---|---|
| Windows x86 (Horizon) | `AS_X86`, MSVC inline assembler | none (`build_plugin.cmd`, unchanged) |
| Windows x64 | `AS_X64_MSVC` | `as_callfunc_x64_msvc_asm.asm` (MASM, `enable_language(ASM_MASM)`) |
| Linux x86_64 | `AS_X64_GCC` | none: `as_callfunc_x64_gcc.cpp` has inline assembler |
| Android arm64 / Linux arm64 | `AS_ARM64` | `as_callfunc_arm64_gcc.S` |

`plugins/scripts/CMakeLists.txt` builds the library and `as_native_calls` (ints, int64, float/double mixed, a string
by value, a method on an object, `bool`/8/16-bit arguments with dirty upper bytes, called from a script). Checked: runs
on Windows x64 (MSVC, the MASM file is assembled and linked) and on Linux x86_64 with gcc 13 and clang 18 (Ubuntu 24.04
in WSL2, 2026-12-21); builds and links for Android arm64 (`CallARM64*` from the `.S` file in the binary) and x86_64 with
NDK 28 clang. Not checked: a run on an arm64 device.

AngelScript 2.38.0 itself does not build for Android as shipped: in `add_on/scriptstdstring/scriptstdstring.cpp`
(`parseFloat`) an `#endif` stands one line too early, so with `ANDROID` defined `uselocale(orig_locale)` names an
undeclared variable. I did not edit the vendored file; the CMake build compiles that one file with `-UANDROID`
(bionic has `uselocale` since API 21). Worth reporting upstream.

### The clang crash (x86-64, fixed 2026-12-21)

With clang from -O1 the scripts plugin crashed at engine start, in `string + bool` (`AddStringBool` of the string add-on).
The cause is how AngelScript passes small arguments, not its inline assembler:

- a `bool` (or 8/16-bit integer) argument has a 32-bit slot on the script stack, and only its low byte is defined. A
  `bool` a C++ function returned is stored with the whole 32 bits of EAX, whose upper bytes the ABI leaves open;
- `CallSystemFunctionNative` (`as_callfunc_x64_gcc.cpp`) copied the raw slot into the register. The value in the crash:
  `0x88026a01`, meant as `true`;
- gcc's callees use only the low byte. clang's callees on x86-64 expect the caller to have extended small arguments to
  32 bits (gcc and clang callers always do; the ABI document does not ask for it). It compiles the length of
  `b ? "true" : "false"` as `b ^ 5`: `0x88026a04` bytes to copy, segfault.

That is why -O0 (tests bit 0) and `-fno-builtin` (`strlen` is called instead of folded) hid it; every other `bool`,
`int8`, `int16` argument could still arrive wrong. The fix extends these arguments in `CallSystemFunctionNative`
(`ExtendSmallArg`, my one change to AngelScript, `third_party/README.md`); no build option does that.
`as_native_calls` now calls C++ with such dirty slots.

Which targets had it: x86-64 with clang, so Linux and also Android x86_64 (emulator, ChromeOS). Android arm64 did not:
clang follows the AAPCS64 there, which leaves the upper bits to the callee, and the arm64 build of the test masks them
(`tst w0, #0x1` in `boolLength`, `ldrb` for a `bool` on the stack, `tst w21, #0x1` in `AddStringBool`). Checked by running:
Linux x86_64 with clang 18 and gcc, Android x86_64 (NDK 28, a static `as_native_calls` on a Linux kernel): both clang
builds failed the new checks before the fix and pass now. arm64: read from the disassembly, not run (no device, no qemu).

What the plugin itself still needs before it builds outside Windows x86 (none of it is AngelScript's):

- `fsutil.cpp`: file access, folder walks and UTF-8/UTF-16 conversion with Win32 (`CreateFileW`, `FindFirstFileW`,
  `MultiByteToWideChar`) and `std::wstring` paths. To `std::filesystem` with UTF-8 paths.
- `api_io.cpp`: `std::wstring` paths from `fsutil`; follows from the above.
- `budget.cpp`: `QueryPerformanceCounter`; `engine.cpp`, `plugin_main.cpp`: `GetTickCount64`. To `std::chrono::steady_clock`.
- `engine.cpp:121`: `__try`/`__except` around script execution. Has no counterpart off MSVC; the adapter's guard
  covers C++ exceptions, but not access violations (on Linux/Android a crash in a script binding ends the game).
- `api_core.cpp`: `localtime_s`; `plugin_main.cpp`: `strncpy_s`, `data_folder_w`, `GetModuleHandleW(L"TMCompPatch.dll")`.
  Portable equivalents; the Competition Patch check is not needed on OpenTMF.
- `api_reflection.cpp` with Node Explorer's read layer and `src/reflect/reflect.cpp`: reads the game's memory by
  engine class. Not possible on OpenTMF (no engine objects): leave it out of that build and give the scripts the
  typed data (`get_car_state`, checkpoint times) instead.
- `api_game.cpp`, `engine.cpp`: game names and `#if` words per `HORIZON_GAME_*`; OpenTMF (0x20) needs its own
  ("opentmf", `OPENTMF`).
- The plugin build itself: a CMake target for the plugin sources plus `horizon_on_opentmf.h`.

OpenTMF's open point 26 (their PLUGIN-API.md, 15) is ours: our Linux installers in the TM Horizon launcher restore
Unix file modes only in `hosting/deps.rs:70-72` (2026-12-21: also the TMLoader product install, PR #22). Checked on tm-hub-mono `origin/main` (077543c, launcher 0.5.8): the
other extractors (`horizonhost.rs:577` and `:862`, `addons.rs:181`, `catalogmods.rs:219`, `eswcmods.rs:258`) write
files without their mode. It matters for OpenTMF's executables in the Linux zip (`tmf-client`, `opentmf`,
`render-bench`), not for `.so` plugins (`dlopen` needs no execute bit). Still open; the fix belongs in tm-hub-mono, and
the zip has to be packed with modes (a zip written by Python on Windows has none).

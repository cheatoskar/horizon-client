# Horizon plugins on OpenTMF (`horizon_on_opentmf.h`)

OpenTMF (the Rust TMNF/TMUF) loads native plugins through its own ABI, `opentmf_plugin.h` (DRAFT revision 2,
OpenTMF commit 33c27b9). It is close to `horizon_plugin.h` on purpose. This header lets a plugin written for Horizon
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

Guard: a C++ exception in any call into the plugin is caught, logged ("stopped: a panel failed (...)"), shown as
an error toast, and the plugin gets no more calls until it is loaded again. The adapter also calls OpenTMF's
`disable_self(plugin, reason)` (ABI v1, OpenTMF 33c27b9), so the host lists the plugin as failed and stops calling it
(only `shutdown` at exit). A host table that ends before that entry, or leaves it NULL, gets no call; the adapter's own
stop is the fallback.

## What does not map

| Horizon | On OpenTMF | Who it hits |
|---|---|---|
| `engine_pointer`, `reflect_offset`, `reflect_method`, `HorizonEvent.engine_*` | NULL / -1 | everything that reads the game's memory: Node Explorer, the scripts plugin's reflection API, WR Hunter and Input Display (game reads in `client-common/gameread.cpp`), eswc-autosave, performance. They need OpenTMF's typed data (`get_car_state`, `get_checkpoint_times`, ghosts) instead. |
| `device`, `set_device_callbacks`, `HORIZON_CAP_DEVICE` | NULL / no-op, logged | TMVS and other renderers (OpenTMF does not hand out its GPU device; its shader section is the way); performance; TMX Browser only uses it to find the game window. |
| `bridge_request`, `bridge_state` | `NOT_SUPPORTED` / `BRIDGE_OFF` | WR Hunter and TMX Upload: switch to `hzot::host()->http_request` (OpenTMF has a TMX allow list). TMX Browser has its own WinINet code (`tmx_net.cpp`), which is Windows only and has to move to `http_request` too. |
| `HORIZON_HOST_FLAG_COMPETITION_PATCH` | never set | nothing to do: there is no Competition Patch on OpenTMF. |
| `is_pb` | OpenTMF: better than the profile's record; Horizon: better in this session | plugins that count session bests. |
| play modes 5 (hot seat) and 6 (split screen) | passed on as they are | plugins that compare with `HORIZON_MODE_SOLO` treat them as "not solo". Players 1-3 of a split screen are not sent (the adapter uses `subscribe`, player 0). |
| `game_info()->game` | 0x20 | plugins that switch on `HORIZON_GAME_TMNF`/`TMUF` need a case for it (or `HZOT_GAME_ID`). |
| Windows calls in the plugin itself (`localtime_s`, `getenv_s`, `_wfopen`, Win32) | not the adapter's job | the sample, scripts, TMX Browser and others need portable code before they build for Linux/Android. |
| ImGui stack repair after an exception | not done by the adapter | the adapter stops the plugin, but a throw between `Begin` and `End` leaves ImGui's stacks open: OpenTMF's host has to repair them around plugin calls like Horizon's `imguiGuardedCall` does. |
| `HorizonPlugin_*` export names | not exported | a Horizon host would not find the library: one build per host. |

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
Both are now in `third_party/angelscript/source/`, unchanged from the official SDK zip, and
`third_party/angelscript/CMakeLists.txt` picks them:

| Target | AngelScript config | File |
|---|---|---|
| Windows x86 (Horizon) | `AS_X86`, MSVC inline assembler | none (`build_plugin.cmd`, unchanged) |
| Windows x64 | `AS_X64_MSVC` | `as_callfunc_x64_msvc_asm.asm` (MASM, `enable_language(ASM_MASM)`) |
| Linux x86_64 | `AS_X64_GCC` | none: `as_callfunc_x64_gcc.cpp` has inline assembler |
| Android arm64 / Linux arm64 | `AS_ARM64` | `as_callfunc_arm64_gcc.S` |

`plugins/scripts/CMakeLists.txt` builds the library and `as_native_calls` (ints, int64, float/double mixed, a string
by value, a method on an object, called from a script). Checked: runs on Windows x64 (MSVC, the MASM file is
assembled and linked); builds and links for Android arm64 (`CallARM64*` from the `.S` file in the binary) and x86_64
with NDK 28 clang. Not checked: a real Linux build with gcc and glibc (no Linux machine or WSL here) and a run on an
arm64 device.

AngelScript 2.38.0 itself does not build for Android as shipped: in `add_on/scriptstdstring/scriptstdstring.cpp`
(`parseFloat`) an `#endif` stands one line too early, so with `ANDROID` defined `uselocale(orig_locale)` names an
undeclared variable. I did not edit the vendored file; the CMake build compiles that one file with `-UANDROID`
(bionic has `uselocale` since API 21). Worth reporting upstream.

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
Unix file modes only in `hosting/deps.rs:70-72`. Checked on tm-hub-mono `origin/main` (077543c, launcher 0.5.8): the
other extractors (`horizonhost.rs:577` and `:862`, `addons.rs:181`, `catalogmods.rs:219`, `eswcmods.rs:258`) write
files without their mode. It matters for OpenTMF's executables in the Linux zip (`tmf-client`, `opentmf`,
`render-bench`), not for `.so` plugins (`dlopen` needs no execute bit). Still open; the fix belongs in tm-hub-mono, and
the zip has to be packed with modes (a zip written by Python on Windows has none).

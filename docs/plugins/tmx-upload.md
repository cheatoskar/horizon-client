# TMX Upload

Plugin id `tmx-upload`. All games, online-ok, live toggle, **off by default**. It offers the replays you drive to an uploader on the same PC: TM Horizon, or the browser extension of the 100% TMX mod. It does not talk to TMX itself and never sends anything on its own.

## What it does

1. Listens for `REPLAY_SAVED` (the game or another plugin such as ESWC Autosave wrote a replay file).
2. Queues the file if it passes the rules below (newest first, the last 20 are kept).
3. Serves the queue over a local HTTP bridge. The uploader pairs once (you press Allow in the game), takes the file and reports the result back. The page in the Horizon menu lists the last 10 results.

## The page

One status line, then the buttons and the results:

- **Uploader: waiting (port 27311)**: the bridge runs, no uploader has called yet. **Uploader: connected (TM Horizon)**: an uploader called this start (TM Horizon, the browser extension or another app). **Uploader: other mod (port N)**: another mod already runs the bridge on that port (checked again every 30 s). **Uploader: no free port**: 27311-27315 are all taken. **Uploader: off**: the module is switched off.
- **Upload last**, **Forget apps** (see below), **Queue: n** (replays waiting for an uploader), **Results** (OK / Failed, time, map, detail and link).

## Rules for a queued replay

- The file name ends in `.Replay.Gbx` and the file exists.
- The local player finished the map that is loaded now (a `FINISH` with `is_local_player` since the last `MAP_LOADED` or `RACE_START`). Replays saved while watching a replay are never queued.
- `verified` in the offer is true when the map UID of the loaded map is found in the first 64 KB of the file. The launcher skips unverified offers. When the host cannot read the UID (empty string), nothing is verified.
- Two files for one finish (ESWC Autosave writes the full multi-ghost replay and then `<name> TMX.Replay.Gbx` with only your ghost): the `TMX` copy wins, the other one is dropped from the queue.
- "Upload last" offers the newest queued replay again under a new id. If your latest finish is not in the queue yet it first asks the host to save the replay (`save_replay`); where the host returns "not supported" it offers the newest queued one instead.

## Pairing

`POST /v1/pair` shows "TM Horizon wants to upload replays. Allow / No" on the plugin page, and as a small window at the top of the screen while the menu is closed. The question stands 180 s after the last request (the launcher asks every 2 s, so it stays while the launcher waits). After No the same ask is answered `denied` for 60 s. After Allow, the next `/v1/pair` returns a key. Keys are kept in the plugin settings (`Tokens`, up to 8), so a restart does not ask again. "Forget apps" deletes them; the apps then get 401 and ask again.

## Protocol (same as `bridge.cpp` of the 100% TMX mod)

HTTP/1.1 on `127.0.0.1` only, the first free port of 27311-27315, `Connection: close`, no CORS headers. A request whose `Host` is not `127.0.0.1` or `localhost` gets 403 (DNS rebinding). Authenticated requests carry `X-TMX-Key`.

| Request | Answer |
|---|---|
| `GET /v1/ping` | `{"ok":true,"mod":"horizon-tmx-upload 0.1.0","bridge":"horizon-host"}` |
| `POST /v1/pair` | `{"ok":false,"status":"pending"}` / `{"ok":false,"status":"denied"}` / `{"ok":true,"key":"..."}` |
| `GET /v1/hello` | `{"ok":true,"mod":"...","game":"<site code>","linked":true}` |
| `GET /v1/next?wait=N` | long poll, N up to 55 s: `{"ok":true,"upload":{id,site,trackId,mapName,fileName,timeMs,verified}}` or `"upload":null`. Newest queued replay first; it is offered again until `/v1/result`. |
| `GET /v1/file?id=` | the replay bytes (`application/octet-stream`), 404 for an unknown id |
| `POST /v1/result` | body `{"id","ok","detail"}` (optional `link`): removes the job, 404 for an unknown id |

Site codes in `site` and `game`: `tmn` (ESWC), `tms` (Sunrise), `tmo` (Original), `tmnf`, `tmuf`.

Differences from the mod: `trackId` is always 0 (the plugin does not know the TMX id; TMX finds the map from the file), `linked` is always true, the answer to a refused pairing is `denied` instead of `pending` for 60 s, ids are `<n>-<random>`, and the key is one per paired app (not one for the install).

## TM Horizon's switch for this game (0.1.2)

TM Horizon has one upload switch per game (Settings > TMX upload). Its handover endpoint `GET /v1/uploader` on the first of 127.0.0.1:27321-27325 lists the exchanges whose switch is on (`"sites"`), also with every switch off (`"uploading":false,"sites":[]`, TM Horizon 0.5.7 and later). The plugin asks it every 5 s on its own thread, also while the module is switched off, and maps its site code to the exchange (`tmn` nations.tm-exchange.com, `tms` sunrise, `tmo` original, `tmnf` tmnf.exchange, `tmuf` tmuf.exchange).

- **Off in TM Horizon** (TM Horizon answers, this game's exchange is not listed) and the browser extension has not called in the last 90 s: new replays are not queued (note "Not offered: TMX upload for this game is off in TM Horizon."), replays still waiting are no longer offered, Upload last does nothing, and the status line says **Uploader: off in TM Horizon**. TM Horizon itself is never offered a replay of a game it has switched off (it would only answer "off").
- **The browser extension is around**: replays are still queued and offered to it (it is a separate uploader with its own switch), not to TM Horizon.
- **No answer** (TM Horizon not running, or older than 0.5.7 with every switch off): as before.
- **This module switched off while TM Horizon's switch is on** (TM Horizon 0.5.7 and older, not paired, TM Horizon did not take it): the page says that TM Horizon still uploads the game's new replays (it finds them in the replay folder by itself) and where to turn that off.

## Switching the module switches TM Horizon (0.1.3)

Switching this module off in the game switches TM Horizon's upload for this game off too; switching it on again asks TM Horizon to undo that.

- **Channel**: the host's bridge to TM Horizon (`bridge_request`, ABI 1.3, see [client-bridge.md](../client-bridge.md)): `POST /v1/upload/switch` with `{"site":"<site code>","on":false}` (or `true`). The host adds its pairing key; the module opens no socket for it and holds no key. TM Horizon only takes it for the game the key was paired for (TMNF and TMUF count as one).
- **Only to a TM Horizon that knows it**: its handover answer has `"gameSwitch": 1` (0.5.8). With an older TM Horizon, without TM Horizon or without pairing nothing is sent, and the page keeps the note above. A switch-off waiting for that goes out once TM Horizon answers and is paired, as long as the game runs.
- **Off**: sent when the player switches the module off in the menu. While the module is off the host drops the answers, so the module looks at the handover answer: once its game is no longer listed the page says **Off in TM Horizon too.**; until then **Switching off in TM Horizon...**. At most three sends, 10 s apart. The setting `LauncherOff` = 1 remembers that this module switched TM Horizon off.
- **On**: sent when the module is switched on in the menu, and at a start with the module on while `LauncherOff` is 1. TM Horizon only turns on what the game turned off; a switch the player turned off in TM Horizon stays off, and the status line then says **Uploader: off in TM Horizon** (tooltip: turn it on in TM Horizon). The answer (or a refusal) clears `LauncherOff`.
- What TM Horizon switches (TMUF also turns TMNF off, the rules for "on") is in TM Horizon's `docs/design/tmx-autoupload.md`, "Switched off in the game".
- Not covered: switched off while TM Horizon was closed, and the game closed before TM Horizon started. A module that is off is not loaded at the next start, so nothing is sent; TM Horizon's switch stays on.

## Coexistence

When the 100% TMX mod (Forever) already runs its bridge, a second server would split the uploaders. Before binding, the plugin sends `GET /v1/ping` to 27311-27315. If something answers `{"ok":true,"mod":...}`, it stays passive ("Another mod runs the upload bridge") and checks again every 30 s. It starts its own server when the other one is gone. The server only runs while the plugin is switched on; switching off or leaving the game stops it and joins its threads within a fraction of a second.

## Threads

The server runs on its own thread (plus a short-lived thread per client). It shares state with the game thread under one mutex, never calls the host (log lines are queued, settings are written through `run_on_game_thread`).

## Not covered

- Forever: the host sends no game events there yet, so nothing is queued automatically; "Upload last" has nothing to offer.
- Sunrise: no finish events yet, same effect.
- A replay saved by hand after a finish in the same map is queued too (it is a replay of this map by you).
- Test hook `HorizonPlugin_TestHook` (used by `tests\fake_host.cpp`) answers the pairing prompt and reads the state; the game never calls it; ops 7-9 point it at a fake TM Horizon handover port and read the switch it saw, op 10 moves the bridge to other ports (the tests use 27411-27415, so a game running on the same PC does not stop them), ops 12-14 read and run the switch for TM Horizon.

## On OpenTMF

The same source builds as an OpenTMF plugin (`sdk/opentmf/README.md`, `plugins/tmx-upload/opentmf/`). OpenTMF has no rule that lets a plugin listen on 127.0.0.1 (its plugin API lists "Loopback-Server (TMX Upload)" as not in v1), so there the plugin starts no bridge, does not look at TM Horizon's port and sends no upload switch. The page says "Uploader: not available in OpenTMF yet". The queue, "Upload last" and the request handler are the same code and tested; what OpenTMF would have to provide is a local server permission (fixed ports on 127.0.0.1, nothing else) before an uploader can reach the replays. TMX has to agree before the plugin is offered for OpenTMF.

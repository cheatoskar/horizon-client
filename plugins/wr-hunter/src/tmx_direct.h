// OpenTMF: TM Horizon's bridge paths for WR Hunter answered straight from the exchange with the host's http_request,
// the same JSON the launcher sends (tm-horizon-public apps/launcher/src-tauri/src/clientbridge.rs: record, records,
// replay). One exchange per call: WR Hunter tries the next one itself (wrh::nextSite).
//   GET /v1/tmx/record?game=<code>&uid=<uid>             {"ok","found","site","trackId","replayId","time","player"}
//   GET /v1/tmx/records?game=<code>&uid=<uid>&count=<n>  {"ok","found","site","trackId","more","records":[{rank,time,player,replayId}]}
//   GET /v1/tmx/replay?game=<code>[&site=<code>]&id=<id> the replay file (GBX), 404 not on TMX, 502 no replay
// The callback runs on the game thread at the end of a frame (OpenTMF's main-thread http callbacks), as the bridge's.
#pragma once

#include <string>

#include "horizon_plugin.h"

namespace wrh {

HorizonResult tmxDirectRequest(const char* method, const char* path, HorizonBridgeCallback cb, void* user);
// Every request still running is cancelled; their callbacks are not called any more.
void tmxDirectCancel();
// The plugin is switched off: OpenTMF cancels its requests and never calls their callbacks. So every open request ends
// here with HORIZON_BRIDGE_ERR_CANCELLED, as the bridge does it on Horizon. Returns how many there were.
int tmxDirectPause();

// The pure parts (unit tested in the fake host): exchange host of a site code ("" unknown), the answers' JSON.
std::string tmxHost(const std::string& code);
std::string recordAnswer(const std::string& tracksJson, const std::string& host);
long long trackIdOf(const std::string& tracksJson);
std::string recordsAnswer(const std::string& replaysJson, const std::string& host, long long trackId, int count);

} // namespace wrh

// WR Hunter: a LiveSplit-style split widget for TrackMania. At each checkpoint: the split time against the
// personal best and against a chosen target (TMX record, the race's best ghost, a replay file), coloured
// like LiveSplit (ahead/behind, gaining/losing, gold sector), the sum of best sectors, attempts and resets.
// Per map (by UID) the PB, the gold sectors and the last 100 finished runs are kept in the plugin's data
// folder (horizon\data\wr-hunter\maps\<uid>.json).
//
// Where the times come from:
//   ESWC, Sunrise, Original: the host's CHECKPOINT / FINISH events; a burst of CHECKPOINT events (Original sends
//               ~50 per checkpoint) counts once, unknown times come from the run's own clock (wrh::CpEvents).
//   TMNF, TMUF: read-only polling of the local player's checkpoint list (client-common/gameread), by
//               reflection member names; no hook, no write, no game call (Competition Patch 2.0 rule).
// TMX rules: split times are allowed online; nothing shows where a checkpoint is, nothing draws a path.
#define HORIZON_PLUGIN_BUILD
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "imgui.h"
#include "horizon_imgui.h"
#include "horizon_plugin.h"

#include "ckui.h"
#include "common/exit_safe_thread.h"
#include "common/json.h"
#include "common/util.h"
#include "gameread.h"
#include "mapident.h"
#include "replayfile.h"
#include "replayinput.h"
#include "src/splits.h"

namespace {

using ck::fmtDelta;
using ck::fmtTime;
using wrh::kNoDelta;

const HorizonHostApi* g_host = nullptr;
bool g_ui = false;
bool g_enabled = true;
unsigned g_generation = 1; // bridge answers of an older generation (before a map change / Shutdown) are ignored
ck::LiveMem g_mem;
std::unique_ptr<ck::Reader> g_reader;
bool g_forever = false;
// The exchanges a map's UID is looked up on, in order (United Forever: TMUF-X, then TMNF-X), and where the record
// and the top list of the current map were found.
std::vector<std::string> g_sites;
std::string g_recSite, g_topSite;
void askRecord();
void askTop();
ck::IdTable g_ids;
bool g_idsTried = false;
int g_uidOffset = -1;

// the map and its stats
bool g_haveMap = false;
std::string g_mapName;
int g_authorTime = -1;
bool g_uidKnown = false;
wrh::MapStats g_stats;
bool g_dirty = false;

// the live run
std::vector<int> g_live;
int g_runState = 0; // 0 none, 1 running, 2 finished
int g_nowMs = -1;
int g_respawns = -1;
std::vector<int> g_respawnAt; // race time of each respawn press in this run (the Run widget's lost time)
uint64_t g_runClock0 = 0;     // wall clock at the start (race time on games without a polled timer)
int g_runLost = -1;           // the finished run's time lost to respawns
wrh::CpEvents g_cpEvents;    // ESWC/Sunrise/Original: the host's CHECKPOINT events -> real checkpoints
uint64_t g_testClock = 0;    // test hook "clock <ms>": a fixed wall clock instead of GetTickCount64
wrh::FinishResult g_lastFinish;
uint64_t g_flashUntil = 0;
// TMNF/TMUF: the run a watched replay shows (replay viewer, replay editor, a video being shot). The run widgets follow its
// ghost there (its checkpoint list, its respawn presses) at the replay's time, instead of hiding as since 0.4.3.
std::unique_ptr<ck::ReplayWatcher> g_replay;
bool g_replayOn = false;           // a replay's run is what the run widgets show now
wrh::ReplayRun g_replayRun;
uintptr_t g_replayGhost = 0;       // the ghost whose checkpoint list is in g_replayCps
std::vector<int> g_replayCps;      // its checkpoint times, the finish last (unfinished: INT_MAX last)
bool g_runInRace = true;           // the run widgets are registered with HORIZON_PANEL_IN_RACE (hidden in replays)
uint32_t g_videoSerial = 0;        // the video frame read last (ABI 1.13)
// the detailed table: at most this many split lines, then it scrolls
const size_t kRowsShown = 8;
int g_rowsShown = 0;         // lines in the last drawn table (test hook)
size_t g_rowsFollowed = 0;

// the target
enum Target { kTargetPb = 0, kTargetTmx = 1, kTargetGhost = 2, kTargetFile = 3 };
wrh::Comparison g_target;
std::string g_targetStatus;
int g_ghostTimer = 0;
bool g_tmxAsked = false;
// A TMX replay the player chose in the "TMX top" list: the split target for that map until another is chosen.
std::string g_chosenUid, g_chosenName;
std::wstring g_chosenPath;
// The ghost I added to this solo race (TMX top row or Race the record): named in the TMX top list and the splits panel,
// since the game's opponent list on the left does not show it. Checked against the race's ghost list (read only).
wrh::RaceGhost g_raced;
int g_racedTimer = 0;

// replay picker (worker thread)
struct ReplayEntry {
    std::wstring path;
    std::string driver, file;
    int time = -1;
};
std::mutex g_pickMutex;
std::vector<ReplayEntry> g_picked;
std::atomic<bool> g_scanning{false};
horizon::ExitSafeThread g_scanThread; // joinable after a scan until the next one; TmForever exits without Shutdown
std::string g_scanUid;

// all maps (History page)
struct MapRow {
    std::string name, key;
    int pb = -1, attempts = 0, finishes = 0;
};
std::vector<MapRow> g_allMaps;
bool g_allMapsLoaded = false;

uint64_t clockMs() { return g_testClock ? g_testClock : GetTickCount64(); }

int setting(const char* k, int fallback) { return g_host->get_int(g_host->plugin, k, fallback); }
void setSetting(const char* k, int v) { g_host->set_int(g_host->plugin, k, v); }

std::wstring dataFolder() { return g_host->data_folder_w(g_host->plugin); }
std::wstring mapsFolder() { return dataFolder() + L"maps\\"; }
std::wstring statsPath() { return mapsFolder() + horizon::wide(wrh::fileKey(g_stats.key)) + L".json"; }

void save() {
    if (!g_haveMap || g_stats.key.empty() || !g_dirty) return;
    horizon::ensureDir(mapsFolder());
    if (horizon::writeFileAtomic(statsPath(), wrh::toJson(g_stats))) g_dirty = false;
    else g_host->log(g_host->plugin, HORIZON_LOG_WARN, "could not write %s", horizon::utf8(statsPath()).c_str());
    g_allMapsLoaded = false;
}

// ---------------------------------------------------------------- the map's identity
// The engine's id table (map UIDs; in replays the input action names), searched in the exe once.
void ensureIds() {
    if (g_idsTried) return;
    g_idsTried = true;
    const HorizonGameInfo* gi = g_host->game_info();
    const size_t size = gi ? ck::imageSize(g_mem, gi->exe_base) : 0;
    if (size && ck::findIdTable(g_mem, gi->exe_base, size, &g_ids))
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, "map UIDs: id table found (stride %d)", g_ids.stride);
    else
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, "map UIDs: id table not found; maps are kept by name");
    if (g_forever) g_uidOffset = 0xdc;
}

std::string readMapUid(const HorizonEvent* e) {
    if (e && e->map && e->map->uid && *e->map->uid) return e->map->uid;
    const uintptr_t challenge = reinterpret_cast<uintptr_t>(e && e->engine_challenge ? e->engine_challenge : g_host->engine_pointer(HORIZON_ENGINE_CHALLENGE));
    if (!challenge) return std::string();
    ensureIds();
    return ck::challengeUid(g_mem, g_ids, challenge, &g_uidOffset);
}

// ---------------------------------------------------------------- the target
void setTargetFromReplay(const ck::Replay& r, const std::string& name) {
    g_target = wrh::Comparison();
    g_target.name = name;
    g_target.time = r.raceTime;
    g_target.splits = r.checkpoints;
}

void HORIZON_CALL onReplayBytes(void* user, int32_t status, const char*, const void* body, uint32_t len) {
    if (reinterpret_cast<uintptr_t>(user) != g_generation || !g_host) return;
    if (status != 200 || !body || !len) {
        g_targetStatus = status == HORIZON_BRIDGE_ERR_RATE_LIMIT ? "Rate limited, try later" : "No record replay";
        return;
    }
    std::vector<unsigned char> bytes(static_cast<const unsigned char*>(body), static_cast<const unsigned char*>(body) + len);
    ck::Replay r;
    std::string err;
    if (!ck::parseReplay(bytes, true, r, err)) {
        g_targetStatus = "Record unreadable (" + err + ")";
        return;
    }
    horizon::ensureDir(dataFolder() + L"records\\");
    horizon::writeFileAtomic(dataFolder() + L"records\\" + horizon::wide(wrh::fileKey(g_stats.uid)) + L".Replay.Gbx", std::string(bytes.begin(), bytes.end()));
    setTargetFromReplay(r, "TMX record" + (r.driver.empty() ? std::string() : " (" + ck::stripCodes(r.driver) + ")"));
    g_targetStatus = "";
}

void HORIZON_CALL onRecordInfo(void* user, int32_t status, const char*, const void* body, uint32_t len) {
    if (reinterpret_cast<uintptr_t>(user) != g_generation || !g_host) return;
    if (status != 200 || !body) {
        g_targetStatus = status == HORIZON_BRIDGE_ERR_NOT_CONNECTED ? "TM Horizon not running" : "No answer from TMX";
        return;
    }
    horizon::Json j;
    std::string err;
    if (!horizon::JsonParser::parse(std::string(static_cast<const char*>(body), len), j, err)) {
        g_targetStatus = "TMX answer unreadable.";
        return;
    }
    const horizon::Json* found = j.get("found");
    const horizon::Json* rid = j.get("replayId");
    if (!found || found->type != horizon::Json::Bool || !found->b || !rid) {
        const std::string next = wrh::nextSite(g_sites, g_recSite);
        if (!next.empty()) {
            g_recSite = next;
            askRecord();
            return;
        }
        g_targetStatus = "No TMX record";
        return;
    }
    const std::string path = std::string("/v1/tmx/replay?game=") + g_recSite + "&id=" + std::to_string(rid->asInt(0));
    g_targetStatus = "Loading record...";
    g_host->bridge_request(g_host->plugin, "GET", path.c_str(), nullptr, 0, &onReplayBytes, reinterpret_cast<void*>(static_cast<uintptr_t>(g_generation)));
}

void askRecord() {
    const std::string path = std::string("/v1/tmx/record?game=") + g_recSite + "&uid=" + ck::urlEscape(g_stats.uid);
    const HorizonResult hr =
        g_host->bridge_request(g_host->plugin, "GET", path.c_str(), nullptr, 0, &onRecordInfo, reinterpret_cast<void*>(static_cast<uintptr_t>(g_generation)));
    g_tmxAsked = true;
    g_targetStatus = hr == HORIZON_OK ? "Asking TMX..." : "Launcher connection off";
}

void refreshTarget() {
    const int mode = setting("Target", kTargetTmx);
    g_target = wrh::Comparison();
    g_targetStatus.clear();
    g_tmxAsked = false;
    if (!g_haveMap) return;
    if (mode == kTargetPb) return;
    if (mode == kTargetTmx) {
        if (!g_uidKnown) {
            g_targetStatus = "Map UID unknown";
            return;
        }
        // a replay picked in the TMX top list
        if (!g_chosenPath.empty() && g_chosenUid == g_stats.uid) {
            ck::Replay c;
            std::string cerr;
            if (ck::readReplay(g_chosenPath, c, cerr) && c.mapUid == g_stats.uid) {
                setTargetFromReplay(c, g_chosenName);
                return;
            }
        }
        // cached record replay first
        const std::wstring cached = dataFolder() + L"records\\" + horizon::wide(wrh::fileKey(g_stats.uid)) + L".Replay.Gbx";
        ck::Replay r;
        std::string err;
        if (horizon::fileExists(cached) && ck::readReplay(cached, r, err) && r.mapUid == g_stats.uid) {
            setTargetFromReplay(r, "TMX record" + (r.driver.empty() ? std::string() : " (" + ck::stripCodes(r.driver) + ")"));
            return;
        }
        if (!ck::abiAtLeast(g_host, 3) || !g_host->bridge_request) {
            g_targetStatus = "No launcher bridge";
            return;
        }
        g_recSite = g_sites.empty() ? std::string(ck::siteCode(g_host)) : g_sites[0];
        askRecord();
        return;
    }
    if (mode == kTargetGhost) {
        g_targetStatus = g_forever ? "Waiting for ghost" : "TMNF/TMUF only";
        g_ghostTimer = 0;
        return;
    }
    if (mode == kTargetFile) {
        const std::string path = ck::getString(g_host, "TargetFile", "");
        ck::Replay r;
        std::string err;
        if (path.empty()) g_targetStatus = "Pick a replay";
        else if (!ck::readReplay(horizon::wide(path), r, err)) g_targetStatus = "Replay unreadable (" + err + ")";
        else if (g_uidKnown && r.mapUid != g_stats.uid) g_targetStatus = "Replay of another map";
        else setTargetFromReplay(r, "Replay" + (r.driver.empty() ? std::string() : " (" + ck::stripCodes(r.driver) + ")"));
    }
}

void pollGhost() {
    if (setting("Target", kTargetTmx) != kTargetGhost || !g_forever || !g_reader) return;
    if (++g_ghostTimer % 60 != 1) return;
    ck::GhostTimes gt;
    if (g_reader->bestGhost(g_mem, &gt) && (gt.raceTime != g_target.time || gt.cps != g_target.splits)) {
        g_target.name = "Ghost";
        g_target.time = gt.raceTime;
        g_target.splits = gt.cps;
        g_targetStatus.clear();
    }
}

// Twice a second: is the ghost I added still in the race's ghost list? The game rebuilds the list when the race ends
// or the opponents are picked again (then the marks go).
void pollRaced() {
    if (g_raced.state == wrh::GhostState::None || !g_forever || !g_reader) return;
    if (++g_racedTimer % 30 != 1) return;
    std::vector<ck::GhostTimes> list;
    const bool read = g_reader->raceGhosts(g_mem, &list);
    std::vector<int> times;
    std::vector<std::vector<int>> cps;
    for (const ck::GhostTimes& g : list) {
        times.push_back(g.raceTime);
        cps.push_back(g.cps);
    }
    const std::string name = g_raced.name;
    if (wrh::ghostListSeen(&g_raced, read, times, cps))
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, "ghost %s is no longer in the race", name.c_str());
}

// The raced ghost is the split target (addGhostFile set it; another target choice replaces it).
bool racedIsTarget() {
    return g_raced.state != wrh::GhostState::None && g_target.time == g_raced.time && g_target.splits == g_raced.splits;
}

// ---------------------------------------------------------------- run tracking
void startRun() {
    if (!g_haveMap) return;
    if (g_runState == 1 && (!g_live.empty() || g_nowMs > 500)) {
        g_stats.resets++;
        g_dirty = true;
    }
    g_stats.attempts++;
    g_dirty = true;
    g_live.clear();
    g_runState = 1;
    g_respawns = -1;
    g_respawnAt.clear();
    g_runLost = -1;
    g_runClock0 = clockMs();
    g_cpEvents.start(clockMs());
    g_lastFinish = wrh::FinishResult();
    save();
}

void addSplit(size_t index, int time) {
    if (g_runState != 1) return;
    if (index != g_live.size() || g_live.size() >= wrh::kMaxSplits) return;
    g_live.push_back(time);
}

// ESWC/Sunrise/Original: a CHECKPOINT event of the host. Its index is not used: on Original the host sends one event
// per OnCheckpoint call, about 50 at each checkpoint (wrh::CpEvents keeps the first of them).
void onCheckpointEvent(int hostTime) {
    if (g_runState != 1) return;
    int last = 0;
    for (int t : g_live)
        if (t > last) last = t;
    int split = -1;
    if (g_cpEvents.add(hostTime, clockMs(), last, &split)) addSplit(g_live.size(), split);
}

void finishRun(int time, int respawns) {
    if (!g_haveMap || time <= 0) return;
    if (g_runState != 1) {
        // a finish without a start we saw (plugin switched on mid-run): count it, no reset
        g_runState = 1;
    }
    if (g_live.empty() || g_live.back() != time) g_live.push_back(time);
    g_runState = 2;
    const bool hadPb = !g_stats.pb.empty();
    const int oldPb = g_stats.pbTime();
    g_lastFinish = wrh::applyFinish(g_stats, g_live, respawns, static_cast<long long>(::time(nullptr)));
    g_runLost = wrh::lostToRespawns(g_live, g_respawnAt);
    if (!g_stats.runs.empty() && g_stats.runs.back().time == time) g_stats.runs.back().lost = g_runLost;
    g_dirty = true;
    save();
    if (g_lastFinish.pb && hadPb && setting("PbToast", 1)) {
        const std::string text = fmtTime(time) + "  (" + fmtDelta(time - oldPb) + ")";
        ck::toast(g_host, HORIZON_TOAST_OK, "New personal best", text.c_str(), HZ_ICON_TROPHY);
    }
    g_flashUntil = GetTickCount64() + 2500;
}

// ---------------------------------------------------------------- TMX top (the side list)
// The fastest TMX replays of the map, one per driver, asked from the launcher (/v1/tmx/records) when the panel is
// first drawn for a map and kept in records\<uid>.top.json (a day). The panel is a read-only list of times; a replay
// is only loaded through the game's own "Play against" (see "Race the record" below).
enum TopState { kTopIdle = 0, kTopLoading, kTopReady, kTopOff, kTopFailed };
constexpr int kTopCount = 5;
constexpr ULONGLONG kTopCacheMs = 24ull * 3600ull * 1000ull;
int g_topState = kTopIdle;
wrh::TopList g_top;
std::string g_topUid, g_topMap, g_topMsg;
uint64_t g_topRetryAt = 0;
unsigned g_topGen = 0; // the generation the running request belongs to

// The game's own exchange keeps the old name; another one (TMNF-X in United) gets its code in it.
std::wstring topCachePath(const std::string& uid, const std::string& site) {
    const std::wstring tag = g_sites.empty() || site == g_sites[0] ? L"" : L"." + horizon::wide(site);
    return dataFolder() + L"records\\" + horizon::wide(wrh::fileKey(uid)) + tag + L".top.json";
}

// Age of a file in ms (a huge number when it is missing).
ULONGLONG fileAgeMs(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return ~0ull;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER a, b;
    a.LowPart = fa.ftLastWriteTime.dwLowDateTime;
    a.HighPart = fa.ftLastWriteTime.dwHighDateTime;
    b.LowPart = now.dwLowDateTime;
    b.HighPart = now.dwHighDateTime;
    return b.QuadPart > a.QuadPart ? (b.QuadPart - a.QuadPart) / 10000ull : 0ull;
}

void HORIZON_CALL onTopList(void* user, int32_t status, const char*, const void* body, uint32_t len) {
    if (reinterpret_cast<uintptr_t>(user) != g_generation || !g_host) return;
    if (status != 200 || !body) {
        g_topState = status == HORIZON_BRIDGE_ERR_NOT_CONNECTED ? kTopOff : kTopFailed;
        g_topMsg = status == HORIZON_BRIDGE_ERR_RATE_LIMIT ? "Rate limited" : "No answer from TMX";
        return;
    }
    const std::string text(static_cast<const char*>(body), len);
    wrh::TopList t;
    if (!wrh::parseTopList(text, &t)) {
        g_topState = kTopFailed;
        g_topMsg = "TMX answer unreadable";
        return;
    }
    horizon::ensureDir(dataFolder() + L"records\\");
    horizon::writeFileAtomic(topCachePath(g_topUid, g_topSite), text);
    const std::string next = t.found ? std::string() : wrh::nextSite(g_sites, g_topSite);
    if (!next.empty()) {
        g_topSite = next;
        askTop();
        return;
    }
    g_top = t;
    g_topState = kTopReady;
}

// Loads the list of the current map (cache first, unless force). Game thread.
void refreshTop(bool force) {
    if (!g_haveMap || !g_uidKnown) return;
    g_topUid = g_stats.uid;
    g_topMap = g_mapName;
    g_top = wrh::TopList();
    g_topMsg.clear();
    // fresh cached answers, the exchanges in order: the first with records wins; all fresh and empty: no records
    if (!force) {
        bool allFresh = !g_sites.empty();
        wrh::TopList last;
        for (const std::string& site : g_sites) {
            std::string text;
            wrh::TopList t;
            if (fileAgeMs(topCachePath(g_topUid, site)) >= kTopCacheMs || !horizon::readFile(topCachePath(g_topUid, site), text) || !wrh::parseTopList(text, &t)) {
                allFresh = false;
                break;
            }
            last = t;
            if (t.found) {
                g_top = t;
                g_topSite = site;
                g_topState = kTopReady;
                return;
            }
        }
        if (allFresh) {
            g_top = last;
            g_topSite = g_sites.back();
            g_topState = kTopReady;
            return;
        }
    }
    if (!ck::abiAtLeast(g_host, 3) || !g_host->bridge_request) {
        g_topState = kTopOff;
        return;
    }
    g_topSite = g_sites.empty() ? std::string(ck::siteCode(g_host)) : g_sites[0];
    askTop();
}

void askTop() {
    const std::string path = std::string("/v1/tmx/records?game=") + g_topSite + "&uid=" + ck::urlEscape(g_topUid) + "&count=" + std::to_string(kTopCount);
    g_topGen = g_generation;
    const HorizonResult hr = g_host->bridge_request(g_host->plugin, "GET", path.c_str(), nullptr, 0, &onTopList, reinterpret_cast<void*>(static_cast<uintptr_t>(g_generation)));
    g_topState = hr == HORIZON_OK ? kTopLoading : kTopOff;
}

// Called by the panel every frame: asks once per map, and again after the launcher came up.
void ensureTop() {
    if (!g_haveMap || !g_uidKnown) return;
    if (g_topUid != g_stats.uid || g_topState == kTopIdle || (g_topState == kTopLoading && g_topGen != g_generation)) {
        refreshTop(false);
    } else if (g_topState == kTopOff && ck::abiAtLeast(g_host, 3) && g_host->bridge_state && clockMs() >= g_topRetryAt) {
        g_topRetryAt = clockMs() + 3000;
        if (g_host->bridge_state() == HORIZON_BRIDGE_CONNECTED) refreshTop(true);
    }
}

void loadMap(const HorizonEvent* e) {
    save();
    g_generation++;
    g_haveMap = true;
    g_mapName = e->map && e->map->name ? e->map->name : "";
    g_authorTime = e->map ? e->map->author_time : -1;
    const std::string uid = readMapUid(e);
    g_uidKnown = !uid.empty();
    const std::string key = g_uidKnown ? uid : wrh::localKey(g_mapName, g_authorTime);
    g_stats = wrh::MapStats();
    g_stats.key = key;
    std::string text;
    if (horizon::readFile(statsPath(), text)) wrh::fromJson(text, &g_stats);
    g_stats.key = key;
    g_stats.uid = uid;
    if (!g_mapName.empty()) g_stats.name = g_mapName;
    g_live.clear();
    g_runState = 0;
    g_nowMs = -1;
    g_cpEvents.clear();
    g_lastFinish = wrh::FinishResult();
    g_raced = wrh::RaceGhost();
    g_host->log(g_host->plugin, HORIZON_LOG_INFO, "map %s (%s): %d attempts, PB %s", g_mapName.c_str(), g_uidKnown ? "UID" : "local key",
                g_stats.attempts, fmtTime(g_stats.pbTime()).c_str());
    refreshTarget();
}

// Forever: the checkpoint list of the local player, read once a frame.
void pollForever() {
    if (!g_forever || !g_reader || !g_haveMap) return;
    void* race = g_host->engine_pointer(HORIZON_ENGINE_RACE);
    g_reader->poll(g_mem, reinterpret_cast<uintptr_t>(race));
    const ck::Run& r = g_reader->run();
    if (!r.race) return;
    if (r.state == 1) g_nowMs = r.timeMs;
    if (g_runState != 1) return;
    // new splits (the finish comes with the FINISH event: the list's last entry once state is 2)
    for (size_t i = g_live.size(); i < r.cps.size(); i++) {
        if (r.state == 2 && i + 1 == r.cps.size()) break;
        addSplit(i, r.cps[i]);
    }
}

// In a replay: the watched ghost's run at the replay's time (read only, as Input Display reads its inputs). Its checkpoint
// list (TMNF/TMUF CGameCtnGhost +0x94, the one the race's ghosts have; ESWC/Sunrise/Original CConstructionGhost +0x88,
// client-common/legacyreplay.h), checked against its race time; the respawns from its recorded "Respawn" presses.
// Nothing found: g_replayOn stays false and the run widgets stay hidden. Sunrise and Original count as a replay from
// host 0.4.3 (before, the host said "Loading" there).
void pollReplay() {
    const bool was = g_replayOn;
    g_replayOn = false;
    if (!g_replay || !g_reader || !g_host->get_game_state || g_host->get_game_state() != HORIZON_STATE_REPLAY) {
        if (was) g_host->log(g_host->plugin, HORIZON_LOG_INFO, "replay: the run widgets show the player's run again");
        return;
    }
    ensureIds();
    g_replay->poll(g_mem, g_ids, reinterpret_cast<uintptr_t>(g_host->engine_pointer(HORIZON_ENGINE_APP)));
    const uintptr_t ghost = g_replay->playing() ? g_replay->ghost() : 0;
    if (ghost && (ghost != g_replayGhost || g_replayCps.empty())) {
        g_replayGhost = ghost;
        g_replayCps.clear();
        std::vector<int> cps;
        int raceTime = -1;
        if (g_replay->ghostRun(g_mem, &cps, &raceTime) && !cps.empty()) {
            if (raceTime > 0 && cps.back() == raceTime) g_replayCps = cps;      // a finished run: the finish last
            else if (raceTime <= 0) {                                            // not finished: no finish to reach
                g_replayCps = cps;
                g_replayCps.push_back(0x7fffffff);
            }
        }
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, "replay: ghost found, %u checkpoint times%s", static_cast<unsigned>(cps.size()),
                    g_replayCps.empty() ? " (not usable: the run widgets stay hidden)" : "");
    }
    if (!ghost || ghost != g_replayGhost || g_replayCps.empty()) return;
    std::vector<int> respawnTimes;
    const int respawns = g_replay->watching() ? ck::respawnsAt(g_replay->timeline(), 0x7fffffff, &respawnTimes) : -1;
    g_replayRun = wrh::replayRunAt(g_replayCps, g_replay->timeMs(), respawnTimes, respawns);
    g_replayOn = true;
    if (!was) g_host->log(g_host->plugin, HORIZON_LOG_INFO, "replay: the run widgets follow the replay (%s)", respawns < 0 ? "respawns not in its inputs" : "with its respawns");
}

// What the run widgets show: a replay's run while one plays (pollReplay), else the player's own.
const std::vector<int>& shownLive() { return g_replayOn ? g_replayRun.live : g_live; }
int shownState() { return g_replayOn ? g_replayRun.state : g_runState; }
int shownNow() { return g_replayOn ? g_replayRun.nowMs : g_nowMs; }
// In a replay without its run (not found yet, a clip without a ghost): the run widgets draw nothing.
bool replayWithoutRun() { return !g_replayOn && g_replay && g_host->get_game_state && g_host->get_game_state() == HORIZON_STATE_REPLAY; }

// A video's frame (ABI 1.13, HORIZON_PANEL_VIDEO): the replay read again for that frame, once per frame of it (the export
// renders the frame before the host's own frame reads the game).
void videoPoll() {
    const HorizonVideoFrame* v = horizon_video_frame(g_host);
    if (!v || v->serial == g_videoSerial) return;
    g_videoSerial = v->serial;
    pollReplay();
}

// ---------------------------------------------------------------- drawing
// text cut with "..." to a pixel width (map names can be long)
std::string fitText(const std::string& text, float maxW) {
    if (maxW <= 0.0f || ImGui::CalcTextSize(text.c_str()).x <= maxW) return text;
    std::string cut = text;
    while (!cut.empty()) {
        cut.pop_back();
        while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0u) == 0x80u) cut.pop_back();
        if (ImGui::CalcTextSize((cut + "...").c_str()).x <= maxW) return cut + "...";
    }
    return "...";
}

// Text slanted to the right (the fonts have no italic): the quads of what was just added are sheared.
void slantText(ImDrawList* dl, ImFont* f, float size, ImVec2 pos, ImU32 col, const char* t, float bold = 0.0f) {
    const ck::Look L = ck::look(g_host);
    const bool italicFont = !L.legacy && !ck::exchange(L) && f == ck::font(L, ck::kFontTitle);
    const float shear = ck::exchange(L) || italicFont ? 0.0f : 0.22f;
    if (italicFont) bold = 0.0f; // Barlow Condensed ExtraBold Italic: bold and slanted by itself
    const int v0 = dl->VtxBuffer.Size;
    dl->AddText(f, size, pos, col, t);
    if (bold > 0.0f) dl->AddText(f, size, ImVec2(pos.x + bold, pos.y), col, t);
    if (shear <= 0.0f) return;
    const float mid = pos.y + size * 0.5f;
    for (int i = v0; i < dl->VtxBuffer.Size; i++) dl->VtxBuffer[i].pos.x += (mid - dl->VtxBuffer[i].pos.y) * shear;
}

std::string upperAscii(std::string t) {
    for (char& c : t)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return t;
}

// A small ghost (dome, zigzag hem, two eyes) centred at c, h high: an outline, or filled with dark eyes.
void ghostIcon(ImDrawList* dl, ImVec2 c, float h, ImU32 col, bool filled, ImU32 eyeCol, float thick) {
    const float r = h * 0.4f, top = c.y - h * 0.5f, bottom = c.y + h * 0.5f, notch = bottom - h * 0.2f, k = r / 3.0f;
    const ImVec2 mid(c.x, top + r);
    if (filled) {
        dl->PathArcTo(mid, r, 3.14159265f, 6.2831853f, 10);
        dl->PathLineTo(ImVec2(c.x + r, notch));
        dl->PathLineTo(ImVec2(c.x - r, notch));
        dl->PathFillConvex(col);
        dl->AddTriangleFilled(ImVec2(c.x + r - k, notch), ImVec2(c.x + r, notch), ImVec2(c.x + r, bottom), col);
        dl->AddTriangleFilled(ImVec2(c.x - r, notch), ImVec2(c.x - r + k, notch), ImVec2(c.x - r, bottom), col);
        for (int i = -1; i <= 1; i += 2) dl->AddTriangleFilled(ImVec2(c.x + i * k - k, notch), ImVec2(c.x + i * k + k, notch), ImVec2(c.x + i * k, bottom), col);
    } else {
        dl->PathArcTo(mid, r, 3.14159265f, 6.2831853f, 10);
        dl->PathLineTo(ImVec2(c.x + r, bottom));
        dl->PathLineTo(ImVec2(c.x + 2.0f * k, notch));
        dl->PathLineTo(ImVec2(c.x + k, bottom));
        dl->PathLineTo(ImVec2(c.x, notch));
        dl->PathLineTo(ImVec2(c.x - k, bottom));
        dl->PathLineTo(ImVec2(c.x - 2.0f * k, notch));
        dl->PathLineTo(ImVec2(c.x - r, bottom));
        dl->PathStroke(col, ImDrawFlags_Closed, thick);
    }
    const float er = std::fmax(1.0f, h * 0.085f);
    dl->AddCircleFilled(ImVec2(c.x - r * 0.38f, c.y - h * 0.12f), er, filled ? eyeCol : col);
    dl->AddCircleFilled(ImVec2(c.x + r * 0.38f, c.y - h * 0.12f), er, filled ? eyeCol : col);
}

// A chevron of two lines; dir -1 points left, +1 right.
void chevron(ImDrawList* dl, ImVec2 c, float size, int dir, ImU32 col, float thick) {
    const float h = size * 0.5f, w = size * 0.3f;
    dl->AddPolyline(std::vector<ImVec2>{ImVec2(c.x - dir * w * 0.5f, c.y - h), ImVec2(c.x + dir * w * 0.5f, c.y), ImVec2(c.x - dir * w * 0.5f, c.y + h)}.data(), 3,
                    col, 0, thick);
}

// The dark of the widget box (the eyes of a filled ghost).
ImU32 boxDark() {
    const ck::Palette p = ck::palette(g_host);
    return ImGui::GetColorU32(ImVec4(p.widgetBg.x, p.widgetBg.y, p.widgetBg.z, 1.0f));
}

// The strip behind a widget: square, dark, semi-transparent. A host with HORIZON_PANEL_SQUARE (ABI 1.7) paints that
// itself in the player's colour and opacity; an older one has a rounded card, so I cover it.
void stripBackground(ImDrawList* dl) {
    if (ck::abiAtLeast(g_host, 7)) return;
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    dl->AddRectFilled(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), ck::u32(ck::palette(g_host).widgetBg));
}

// A band behind a row (the raced ghost, my own time).
void rowBand(ImDrawList* dl, ImVec2 at, float w, float h, float padX, ImU32 col) {
    dl->AddRectFilled(ImVec2(at.x - padX, at.y), ImVec2(at.x + w + padX, at.y + h), col);
}

// text cut with "..." so that it fits maxW at the given font and size
std::string cutToWidth(ImFont* f, float size, std::string t, float maxW) {
    if (f->CalcTextSizeA(size, 1e9f, 0.0f, t.c_str()).x <= maxW) return t;
    while (t.size() > 1) {
        t.pop_back();
        while (t.size() > 1 && (static_cast<unsigned char>(t.back()) & 0xC0u) == 0x80u) t.pop_back();
        if (f->CalcTextSizeA(size, 1e9f, 0.0f, (t + "...").c_str()).x <= maxW) return t + "...";
    }
    return "...";
}

// The heading of a widget at the cursor (left aligned), in capitals; returns its height. Stadium: the italic title font;
// Exchange: bold ~15 px with a 2 px accent line under lineW (0: maxW); an older host: the title font, sheared.
float slantHeading(const std::string& text, float maxW, float scale = 0.72f, ImU32 col = 0, float lineW = 0.0f) {
    const float s = ck::uiScale(g_host);
    const ck::Look L = ck::look(g_host);
    ImFont* title = ck::font(g_host, 1);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const std::string full = upperAscii(text);
    if (ck::exchange(L)) {
        ImFont* bold = ck::font(L, ck::kFontBold);
        const float bsz = std::floor(15.0f * s + 0.5f);
        const std::string shown = maxW > 60.0f * s ? cutToWidth(bold, bsz, full, maxW) : full;
        const float w = lineW > 0.0f ? lineW : std::fmax(maxW, bold->CalcTextSizeA(bsz, 1e9f, 0.0f, shown.c_str()).x);
        const float h = ck::drawWidgetTitle(L, dl, at, w, shown.c_str(), bsz, col ? col : ImGui::GetColorU32(ck::palette(g_host).text));
        ImGui::Dummy(ImVec2(w, h));
        return h;
    }
    const float size = title->FontSize * scale;
    // a window that is still measuring itself (auto size) gives no usable width: the text then keeps its own
    const std::string shown = maxW > 60.0f * s ? cutToWidth(title, size, full, maxW) : full;
    slantText(dl, title, size, at, col ? col : ImGui::GetColorU32(ck::palette(g_host).text), shown.c_str(), std::fmax(0.5f, 0.6f * s));
    const float h = std::ceil(size * 1.15f);
    ImGui::Dummy(ImVec2(std::fmax(maxW, title->CalcTextSizeA(size, 1e9f, 0.0f, shown.c_str()).x), h));
    return h;
}

// Right-aligned text in the current table cell / the space left on the line.
void rightAligned(const char* t) {
    const float w = ImGui::CalcTextSize(t).x, avail = ImGui::GetContentRegionAvail().x;
    if (avail > w) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - w);
    ImGui::TextUnformatted(t);
}

// A header row of small uppercase labels in muted text; right[i]: right-aligned over its numbers.
void tableHeads(const char* const* labels, const bool* right, int n) {
    ImGui::PushStyleColor(ImGuiCol_Text, ck::palette(g_host).muted);
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    for (int c = 0; c < n; c++) {
        ImGui::TableSetColumnIndex(c);
        if (right[c]) rightAligned(labels[c]);
        else ImGui::TextUnformatted(labels[c]);
    }
    ImGui::PopStyleColor();
}

// Slanted uppercase text filling the current cell (names).
void slantCell(const std::string& text, ImU32 col) {
    const float s = ck::uiScale(g_host);
    const float w = std::fmax(8.0f, ImGui::GetContentRegionAvail().x);
    const float fs = ImGui::GetFontSize();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(w, ImGui::GetTextLineHeight()));
    const std::string shown = cutToWidth(ImGui::GetFont(), fs, upperAscii(text), w - 4.0f * s);
    slantText(ImGui::GetWindowDrawList(), ImGui::GetFont(), fs, at, col, shown.c_str(), 0.35f * s);
}

// One line of the latest checkpoint deltas, each in its colour (blue faster, red slower; target first, else PB).
void drawCpStrip(const ck::Palette& p, const std::vector<wrh::Row>& rows, int done, float lineW) {
    const float s = ck::uiScale(g_host);
    std::vector<const wrh::Row*> shown;
    for (int i = 0; i < done && i < static_cast<int>(rows.size()); ++i) {
        const wrh::Row& r = rows[static_cast<size_t>(i)];
        if (r.dTarget != kNoDelta || r.dPb != kNoDelta) shown.push_back(&r);
    }
    if (shown.empty()) return;
    // as many of the latest as fit into the line
    const float cellW = ImGui::CalcTextSize("+00.00").x + 10.0f * s;
    const size_t fit = static_cast<size_t>(std::max(1.0f, std::floor(lineW / cellW)));
    const size_t first = shown.size() > fit ? shown.size() - fit : 0;
    const float x0 = ImGui::GetCursorPosX();
    for (size_t i = first; i < shown.size(); ++i) {
        const wrh::Row& r = *shown[i];
        const bool target = r.dTarget != kNoDelta;
        const int d = target ? r.dTarget : r.dPb;
        const ImVec4 c = ck::deltaColour(p, d, target ? r.prevDTarget : r.prevDPb, !target && r.isGold);
        if (i != first) ImGui::SameLine(x0 + cellW * static_cast<float>(i - first));
        ImGui::PushStyleColor(ImGuiCol_Text, c);
        ImGui::TextUnformatted(fmtDelta(d).c_str());
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s %d: %s vs %s", r.finish ? "Finish" : "CP", r.index + 1, fmtDelta(d).c_str(), target ? g_target.name.c_str() : "PB");
    }
}

// The target under the splits. The ghost I added to the race: ghost icon, "VS #2 DRIVER" and its time, the icon yellow
// and "NEXT RUN" while it only starts at the next restart. Any other target: its name and time. Own font and size.
void drawTargetLine(const ck::Palette& p, float lineW) {
    const float s = ck::uiScale(g_host);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* body = ck::font(g_host, 0);
    ImFont* mono = ck::font(g_host, 2);
    const float fs = ImGui::GetFontSize() * 0.92f, monoSz = mono->FontSize;
    const float rowH = std::ceil(ImGui::GetFontSize() * 1.3f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(lineW, rowH));
    const bool raced = racedIsTarget();
    const bool pending = raced && g_raced.state == wrh::GhostState::Pending;
    if (raced) rowBand(dl, at, lineW, rowH, 4.0f * s, pending ? ck::u32(p.warn, 0.20f) : ck::u32(p.widgetGhost));
    const std::string time = fmtTime(g_target.time);
    const float timeW = mono->CalcTextSizeA(monoSz, 1e9f, 0.0f, time.c_str()).x;
    dl->AddText(mono, monoSz, ImVec2(at.x + lineW - timeW, at.y + (rowH - monoSz) * 0.5f + 1.5f * s), ImGui::GetColorU32(p.text), time.c_str());
    float x = at.x;
    if (raced) {
        const float iconH = rowH * 0.74f;
        ghostIcon(dl, ImVec2(x + iconH * 0.45f, at.y + rowH * 0.5f), iconH, ImGui::GetColorU32(pending ? p.warn : p.aheadGain), true, boxDark(),
                  std::fmax(1.0f, 1.3f * s));
        x += iconH * 1.1f + 4.0f * s;
    }
    float right = at.x + lineW - timeW - 8.0f * s;
    if (pending) {
        const float ssz = fs * 0.8f;
        const float tw = body->CalcTextSizeA(ssz, 1e9f, 0.0f, "NEXT RUN").x;
        slantText(dl, body, ssz, ImVec2(right - tw, at.y + (rowH - ssz) * 0.5f), ImGui::GetColorU32(p.warn), "NEXT RUN");
        right -= tw + 8.0f * s;
    }
    const std::string label = raced ? "vs " + g_raced.name : g_target.name;
    const std::string shown = cutToWidth(body, fs, upperAscii(label), right - x);
    slantText(dl, body, fs, ImVec2(x, at.y + (rowH - fs) * 0.5f), ImGui::GetColorU32(raced ? p.text : p.text2), shown.c_str(), 0.35f * s);
}

void drawCompact(const ck::Palette& p, const std::vector<wrh::Row>& rows) {
    const float s = ck::uiScale(g_host);
    ImFont* mono = ck::font(g_host, 2);
    ImFont* title = ck::font(g_host, 1);
    const int n = static_cast<int>(rows.size());
    const int done = static_cast<int>(shownLive().size());
    // the last split's delta (target first, else PB)
    int delta = kNoDelta, prev = kNoDelta;
    bool gold = false;
    const char* against = "";
    if (done > 0 && done <= n) {
        const wrh::Row& r = rows[static_cast<size_t>(done - 1)];
        gold = r.isGold;
        if (r.dTarget != kNoDelta) {
            delta = r.dTarget;
            prev = r.prevDTarget;
            against = racedIsTarget() ? "ghost" : "target";
        } else if (r.dPb != kNoDelta) {
            delta = r.dPb;
            prev = r.prevDPb;
            against = "PB";
        }
    }
    // running: show the delta once behind the next split
    if (shownState() == 1 && shownNow() >= 0) {
        const std::vector<int>& cmp = !g_target.splits.empty() ? g_target.splits : g_stats.pb;
        const int run = wrh::runningDelta(shownLive(), shownNow(), cmp);
        if (run != kNoDelta && (delta == kNoDelta || run > delta)) {
            delta = run;
            prev = kNoDelta;
            gold = false;
        }
    }
    // The widget fits its content (auto-resize). Right-aligning against GetContentRegionAvail() made the window
    // as wide as the text's right edge, which moved the edge again next frame: the window grew every frame
    // until it spanned the screen (seen at the finish). Lines now have a fixed width: kLineW, names cut to fit.
    const float lineW = 300.0f * s;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    stripBackground(dl);
    char cp[32] = "";
    if (n > 0) {
        // count known (the last row is the finish): "CP 2/5", "Finish" once crossed; unknown: "CP 2"
        const bool countKnown = rows.back().finish;
        if (done >= n && countKnown) snprintf(cp, sizeof(cp), "FINISH");
        else if (countKnown) snprintf(cp, sizeof(cp), "CP %d/%d", done, n - 1);
        else snprintf(cp, sizeof(cp), "CP %d", done);
    }
    // header: the map in bold slanted capitals, the checkpoint count at the right
    {
        const float monoSz = mono->FontSize;
        const float cpW = cp[0] ? mono->CalcTextSizeA(monoSz, 1e9f, 0.0f, cp).x : 0.0f;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float h = slantHeading(g_mapName.empty() ? std::string("WR Hunter") : g_mapName, lineW - cpW - 12.0f * s, 0.72f, 0, lineW);
        const float textH = ck::exchange(ck::look(g_host)) ? std::floor(15.0f * s + 0.5f) * 1.2f : h;
        if (cp[0]) dl->AddText(mono, monoSz, ImVec2(at.x + lineW - cpW, at.y + (textH - monoSz) * 0.5f + 1.0f * s), ImGui::GetColorU32(p.text2), cp);
        ImGui::Dummy(ImVec2(lineW, 0));
    }
    // the checkpoint diff like Trackmania (2020): a flat box, the time in white, the difference in a blue (faster) or
    // red (slower) tab; before the first split the clock
    {
        ImFont* body = ck::font(g_host, 0);
        const float msz = mono->FontSize * 1.35f, dsz = title->FontSize * 0.95f;
        const bool haveSplit = done > 0 && done <= n;
        // a delta known: the split time it belongs to; else the clock
        const std::string timeStr = haveSplit && delta != kNoDelta ? fmtTime(rows[static_cast<size_t>(done - 1)].time)
                                    : (shownState() == 1 && shownNow() >= 0 ? fmtTime(shownNow()) : (haveSplit ? fmtTime(rows[static_cast<size_t>(done - 1)].time) : std::string("--")));
        const std::string diffStr = delta == kNoDelta ? std::string() : fmtDelta(delta);
        const float tw = mono->CalcTextSizeA(msz, 1e9f, 0.0f, timeStr.c_str()).x;
        const float dw = diffStr.empty() ? 0.0f : title->CalcTextSizeA(dsz, 1e9f, 0.0f, diffStr.c_str()).x;
        const float gap = 10.0f * s, tabPad = 8.0f * s;
        const float boxH = std::ceil(std::fmax(msz, dsz) * 1.35f);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(lineW, boxH));
        const ck::Look L = ck::look(g_host);
        // Stadium: a light band like its see-through cards; Exchange and Classic: the dark band as before
        const bool lightBand = !L.legacy && !ck::exchange(L);
        dl->AddRectFilled(at, ImVec2(at.x + lineW, at.y + boxH), ck::u32(lightBand ? ImVec4(1.0f, 1.0f, 1.0f, 0.07f) : ImVec4(0.0f, 0.0f, 0.0f, 0.47f)),
                          L.radiusWidget);
        const float total = tw + (diffStr.empty() ? 0.0f : gap + dw + 2.0f * tabPad);
        float x = at.x + (lineW - total) * 0.5f;
        dl->AddText(mono, msz, ImVec2(x, at.y + (boxH - msz) * 0.5f + 1.5f * s), ImGui::GetColorU32(p.text), timeStr.c_str());
        x += tw + gap;
        if (!diffStr.empty()) {
            // the split colour a third darker: white text on it stays readable (ahead #7ab8ff is light)
            ImVec4 c = ck::mix(ck::deltaColour(p, delta, prev, gold), ImVec4(0, 0, 0, 1), L.legacy ? 0.0f : 0.32f); // Classic: as it was
            c.w = 0.92f;
            ck::slantBox(dl, ImVec2(x, at.y + boxH * 0.12f), ImVec2(x + dw + 2.0f * tabPad, at.y + boxH * 0.88f), L.skew, L.radiusWidget, ImGui::GetColorU32(c));
            slantText(dl, title, dsz, ImVec2(x + tabPad, at.y + (boxH - dsz) * 0.5f), ck::u32(p.text), diffStr.c_str(), 0.6f * s);
        }
        if (*against) {
            const std::string cap = std::string("VS ") + upperAscii(against);
            const float csz = ImGui::GetFontSize() * 0.74f;
            const float cw = body->CalcTextSizeA(csz, 1e9f, 0.0f, cap.c_str()).x;
            slantText(dl, body, csz, ImVec2(at.x + lineW - cw - 4.0f * s, at.y + 2.0f * s), ImGui::GetColorU32(p.muted), cap.c_str(), 0.3f * s);
        }
    }
    // the second comparison + the clock
    ImGui::PushFont(mono);
    if (done > 0 && done <= n) {
        const wrh::Row& r = rows[static_cast<size_t>(done - 1)];
        if (r.dTarget != kNoDelta && r.dPb != kNoDelta) {
            ImGui::PushStyleColor(ImGuiCol_Text, ck::deltaColour(p, r.dPb, r.prevDPb, r.isGold));
            ImGui::Text("PB %s", fmtDelta(r.dPb).c_str());
            ImGui::PopStyleColor();
        }
    } else {
        ImGui::PushStyleColor(ImGuiCol_Text, p.text2);
        ImGui::TextUnformatted(shownState() == 1 ? "Go!" : "Waiting for start");
        ImGui::PopStyleColor();
    }
    if (setting("CpStrip", 1)) drawCpStrip(p, rows, std::min(done, n), lineW);
    ImGui::PopFont();
    ImGui::Separator();
    ImGui::PushFont(mono);
    ImGui::PushStyleColor(ImGuiCol_Text, p.muted);
    ImGui::Text("PB  %s", fmtTime(g_stats.pbTime()).c_str());
    if (setting("ShowSob", 1)) {
        ImGui::SameLine(0, 14.0f * s);
        ImGui::Text("SoB %s", fmtTime(wrh::sumOfBest(g_stats)).c_str());
    }
    if (!g_target.splits.empty()) drawTargetLine(p, 300.0f * s);
    else if (!g_targetStatus.empty() && setting("Target", kTargetTmx) != kTargetPb) ImGui::TextUnformatted(fitText(g_targetStatus, 300.0f * s).c_str());
    if (setting("ShowResets", 1)) ImGui::Text("Runs %d  Resets %d  Finishes %d", g_stats.attempts, g_stats.resets, g_stats.finishes);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void drawDetailed(const ck::Palette& p, const std::vector<wrh::Row>& rows) {
    const float s = ck::uiScale(g_host);
    ImFont* mono = ck::font(g_host, 2);
    stripBackground(ImGui::GetWindowDrawList());
    // the accent line (Exchange) runs under the whole table: last frame's width, never less than the old 380 px
    const float headW = std::fmax(380.0f * s, ImGui::GetContentRegionAvail().x);
    slantHeading(g_mapName.empty() ? std::string("WR Hunter") : g_mapName, 380.0f * s, 0.72f, 0, headW);
    const bool haveTarget = !g_target.splits.empty();
    const int cols = haveTarget ? 5 : 4;
    // only the checkpoints this run crossed, at most kRowsShown lines (scrolls, follows the latest); fixed width
    const size_t crossed = std::min(shownLive().size(), rows.size());
    g_rowsShown = static_cast<int>(crossed);
    ImGui::PushFont(mono);
    if (crossed == 0) {
        ImGui::PushStyleColor(ImGuiCol_Text, p.muted);
        ImGui::TextUnformatted(g_haveMap ? "No splits yet" : "No map");
        ImGui::PopStyleColor();
    } else {
        const ImGuiStyle& st = ImGui::GetStyle();
        const float rowH = ImGui::GetTextLineHeight() + st.CellPadding.y * 2.0f;
        const float tableW = (44.0f + 74.0f + 62.0f + (haveTarget ? 62.0f : 0.0f) + 62.0f) * s + st.CellPadding.x * 2.0f * static_cast<float>(cols) +
                             st.WindowPadding.x;
        const float tableH = rowH * static_cast<float>(std::min(crossed, kRowsShown) + 1) + 2.0f;
        if (ImGui::BeginTable("##splits", cols, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX | ImGuiTableFlags_ScrollY,
                              ImVec2(tableW, tableH))) {
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 44.0f * s);
            ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 74.0f * s);
            ImGui::TableSetupColumn("PB", ImGuiTableColumnFlags_WidthFixed, 62.0f * s);
            if (haveTarget) ImGui::TableSetupColumn("Target", ImGuiTableColumnFlags_WidthFixed, 62.0f * s);
            ImGui::TableSetupColumn("Sector", ImGuiTableColumnFlags_WidthFixed, 62.0f * s);
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::PushStyleColor(ImGuiCol_Text, p.muted);
            {
                ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
                const char* heads[] = {"", "TIME", "PB", "TARGET", "SECTOR"};
                for (int c = 0; c < cols; c++) {
                    ImGui::TableSetColumnIndex(c);
                    const char* h = heads[c == 0 ? 0 : (haveTarget || c < 3) ? c : c + 1];
                    if (c == 0) ImGui::TextUnformatted(h);
                    else rightAligned(h);
                }
            }
            ImGui::PopStyleColor();
            for (size_t k = 0; k < crossed; k++) {
                const wrh::Row& r = rows[k];
                ImGui::TableNextRow();
                // the latest row: checkpoints blue, the finish red (TrackMania's split colours, not the menu accent)
                if (k + 1 == crossed && (shownState() == 1 || (shownState() == 2 && r.finish)))
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, r.finish ? ck::u32(p.behindLose, 0.22f) : ck::u32(p.widgetGhost));
                if (k + 1 == crossed && crossed != g_rowsFollowed) {
                    ImGui::SetScrollHereY(1.0f); // the latest split stays in view
                    g_rowsFollowed = crossed;
                }
                ImGui::TableNextColumn();
                ImGui::PushStyleColor(ImGuiCol_Text, r.finish ? p.behindLose : p.aheadGain);
                if (r.finish) ImGui::TextUnformatted("Fin");
                else ImGui::Text("%d", r.index + 1);
                ImGui::PopStyleColor();
                ImGui::TableNextColumn();
                if (r.time >= 0) {
                    rightAligned(fmtTime(r.time).c_str());
                } else {
                    ImGui::PushStyleColor(ImGuiCol_Text, p.muted);
                    rightAligned(r.pbSplit >= 0 ? fmtTime(r.pbSplit).c_str() : "-");
                    ImGui::PopStyleColor();
                }
                ImGui::TableNextColumn();
                if (r.dPb != kNoDelta) {
                    ImGui::PushStyleColor(ImGuiCol_Text, ck::deltaColour(p, r.dPb, r.prevDPb, r.isGold));
                    rightAligned(fmtDelta(r.dPb).c_str());
                    ImGui::PopStyleColor();
                }
                if (haveTarget) {
                    ImGui::TableNextColumn();
                    if (r.dTarget != kNoDelta) {
                        ImGui::PushStyleColor(ImGuiCol_Text, ck::deltaColour(p, r.dTarget, r.prevDTarget, false));
                        rightAligned(fmtDelta(r.dTarget).c_str());
                        ImGui::PopStyleColor();
                    }
                }
                ImGui::TableNextColumn();
                if (r.sector > 0) {
                    ImGui::PushStyleColor(ImGuiCol_Text, r.isGold ? p.gold : p.text2);
                    rightAligned(fmtTime(r.sector).c_str() + (r.sector < 60000 ? 2 : 0));
                    ImGui::PopStyleColor();
                } else if (r.gold > 0) {
                    ImGui::PushStyleColor(ImGuiCol_Text, p.muted);
                    rightAligned(fmtTime(r.gold).c_str() + (r.gold < 60000 ? 2 : 0));
                    ImGui::PopStyleColor();
                }
            }
            ImGui::EndTable();
        }
    }
    ImGui::PopFont();
    ImGui::Separator();
    ImGui::PushFont(mono);
    ImGui::PushStyleColor(ImGuiCol_Text, p.muted);
    if (shownState() == 1 && shownNow() >= 0) ImGui::Text("Time %s", fmtTime(shownNow()).c_str());
    ImGui::Text("PB  %s", fmtTime(g_stats.pbTime()).c_str());
    if (setting("ShowSob", 1)) {
        ImGui::SameLine(0, 14.0f * s);
        ImGui::Text("SoB %s", fmtTime(wrh::sumOfBest(g_stats)).c_str());
    }
    if (haveTarget) drawTargetLine(p, 300.0f * s);
    else if (!g_targetStatus.empty() && setting("Target", kTargetTmx) != kTargetPb) ImGui::TextUnformatted(fitText(g_targetStatus, 300.0f * s).c_str());
    if (setting("ShowResets", 1)) ImGui::Text("Runs %d  Resets %d  Finishes %d", g_stats.attempts, g_stats.resets, g_stats.finishes);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

// Race time now: Forever polls the game's timer; the other games count from the start event.
int raceNowMs() {
    if (g_replayOn) return g_replayRun.state == 1 ? g_replayRun.nowMs : -1;
    if (g_runState != 1) return -1;
    if (g_forever) return g_nowMs;
    return g_runClock0 ? static_cast<int>(clockMs() - g_runClock0) : -1;
}

// The run widgets (Checkpoints, Respawns, No respawns): one state for all three.
struct RunView {
    int passed = 0, total = -1;  // checkpoints passed in this run; of the map (-1 unknown; laps count as checkpoints)
    bool finished = false;
    int respawns = 0;
    int clean = -1;              // race time minus the time lost to respawns (-1 unknown)
    int lost = 0;
};
RunView runView() {
    RunView v;
    const size_t known = !g_stats.pb.empty() ? g_stats.pb.size() : g_target.splits.size();
    v.total = known > 1 ? static_cast<int>(known) - 1 : -1;
    if (g_replayOn) {
        // a replay's run: its own checkpoint count, its respawns (-1: the replay does not say)
        const wrh::ReplayRun& r = g_replayRun;
        if (g_replayCps.size() > 1 && g_replayCps.back() != 0x7fffffff) v.total = static_cast<int>(g_replayCps.size()) - 1;
        v.finished = r.state == 2;
        v.passed = std::max(0, static_cast<int>(r.live.size()) - (v.finished ? 1 : 0));
        v.respawns = r.respawns;
        v.lost = r.respawns > 0 ? wrh::lostToRespawns(r.live, r.respawnAt) : 0;
        if (v.finished && !r.live.empty()) v.clean = r.live.back() - v.lost;
        else if (r.state == 1 && r.nowMs >= 0) v.clean = r.nowMs - v.lost;
        return v;
    }
    v.finished = g_runState == 2;
    v.passed = std::max(0, static_cast<int>(g_live.size()) - (v.finished ? 1 : 0));
    v.respawns = std::max(static_cast<int>(g_respawnAt.size()), g_respawns < 0 ? 0 : g_respawns);
    if (v.finished && !g_live.empty()) {
        v.lost = g_runLost < 0 ? 0 : g_runLost;
        v.clean = g_live.back() - v.lost;
    } else if (g_runState == 1) {
        v.lost = wrh::lostToRespawns(g_live, g_respawnAt);
        const int now = raceNowMs();
        if (now >= 0) v.clean = now - v.lost;
    }
    return v;
}

void HORIZON_CALL drawRunCp(void*) {
    if (!g_ui) return;
    HorizonImGuiFrame frame(g_host); // a video's frame: its own ImGui context (HORIZON_PANEL_VIDEO)
    videoPoll();
    if (replayWithoutRun()) return;
    const RunView v = runView();
    char b[48];
    if (v.finished) snprintf(b, sizeof(b), "Finished");
    else if (v.total > 0) snprintf(b, sizeof(b), "CP %d / %d", v.passed, v.total);
    else snprintf(b, sizeof(b), "CP %d", v.passed);
    ImGui::PushFont(ck::font(g_host, 2));
    ImGui::TextUnformatted(b);
    ImGui::PopFont();
}

void HORIZON_CALL drawRunRespawns(void*) {
    if (!g_ui) return;
    HorizonImGuiFrame frame(g_host);
    videoPoll();
    if (replayWithoutRun()) return;
    const ck::Palette p = ck::palette(g_host);
    const RunView v = runView();
    ImGui::PushStyleColor(ImGuiCol_Text, v.respawns > 0 ? p.text : p.muted);
    if (v.respawns < 0) ImGui::TextUnformatted("Respawns -"); // a replay whose inputs don't say
    else ImGui::Text("Respawns %d", v.respawns);
    ImGui::PopStyleColor();
}

void HORIZON_CALL drawRunClean(void*) {
    if (!g_ui) return;
    HorizonImGuiFrame frame(g_host);
    videoPoll();
    if (replayWithoutRun()) return;
    const ck::Palette p = ck::palette(g_host);
    const RunView v = runView();
    ImGui::PushStyleColor(ImGuiCol_Text, p.muted);
    ImGui::TextUnformatted("No respawns");
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::PushFont(ck::font(g_host, 2));
    ImGui::TextUnformatted(v.clean >= 0 ? fmtTime(v.clean).c_str() : "-");
    ImGui::PopFont();
    if (v.finished && v.respawns > 0) {
        ImGui::PushStyleColor(ImGuiCol_Text, p.aheadGain);
        ImGui::TextUnformatted(wrh::lostText(v.lost, v.respawns).c_str());
        ImGui::PopStyleColor();
    }
}

void HORIZON_CALL drawSplits(void*) {
    if (!g_ui) return;
    HorizonImGuiFrame frame(g_host);
    videoPoll();
    if (replayWithoutRun()) return;
    const ck::Palette p = ck::palette(g_host);
    const std::vector<wrh::Row> rows = wrh::buildRows(shownLive(), g_stats, g_target, shownState() == 2);
    ImGui::PushID("wrh-splits");
    g_rowsShown = 0;
    if (setting("Layout", 0) == 1) drawDetailed(p, rows);
    else drawCompact(p, rows);
    if (!g_replayOn && g_runState == 2 && GetTickCount64() < g_flashUntil && g_lastFinish.pb) {
        ImGui::PushStyleColor(ImGuiCol_Text, p.gold);
        ImGui::TextUnformatted(g_lastFinish.firstRun ? "First finish" : "Personal best!");
        ImGui::PopStyleColor();
    }
    ImGui::PopID();
}

void loadAllMaps() {
    g_allMaps.clear();
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((mapsFolder() + L"*.json").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        g_allMapsLoaded = true;
        return;
    }
    do {
        std::string text;
        wrh::MapStats st;
        if (horizon::readFile(mapsFolder() + fd.cFileName, text) && wrh::fromJson(text, &st))
            g_allMaps.push_back(MapRow{st.name.empty() ? st.key : st.name, st.key, st.pbTime(), st.attempts, st.finishes});
    } while (FindNextFileW(h, &fd) && g_allMaps.size() < 2000);
    FindClose(h);
    std::sort(g_allMaps.begin(), g_allMaps.end(), [](const MapRow& a, const MapRow& b) { return a.attempts > b.attempts; });
    g_allMapsLoaded = true;
}

void HORIZON_CALL drawHistory(void*) {
    if (!g_ui) return;
    const ck::Palette p = ck::palette(g_host);
    const float s = ck::uiScale(g_host);
    const bool narrow = ck::narrow(g_host); // pop-out or small window: fewer columns
    if (g_haveMap) {
        ImGui::Dummy(ImVec2(0, 2.0f * s));
        slantHeading(g_mapName.empty() ? std::string("This map") : g_mapName, ImGui::GetContentRegionAvail().x, 0.7f, ImGui::GetColorU32(p.accent2));
        ImGui::TextWrapped("PB %s   SoB %s   Runs %d   Resets %d   Finishes %d", fmtTime(g_stats.pbTime()).c_str(),
                           fmtTime(wrh::sumOfBest(g_stats)).c_str(), g_stats.attempts, g_stats.resets, g_stats.finishes);
        if (!g_stats.golds.empty() && g_stats.golds.size() == g_stats.pb.size()) {
            const std::vector<int> pbSec = wrh::sectors(g_stats.pb);
            ImGui::PushStyleColor(ImGuiCol_Text, p.muted);
            ImGui::TextUnformatted("Gold sectors");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Time to gain against the PB.");
            ImGui::PopStyleColor();
            std::string line;
            for (size_t i = 0; i < g_stats.golds.size(); i++) {
                char b[64];
                snprintf(b, sizeof(b), "%s%s %s (%s)", i ? "   " : "", i + 1 == g_stats.golds.size() ? "Fin" : std::to_string(i + 1).c_str(),
                         fmtTime(g_stats.golds[i]).c_str() + (g_stats.golds[i] < 60000 ? 2 : 0), fmtDelta(g_stats.golds[i] - pbSec[i]).c_str());
                line += b;
            }
            ImGui::PushStyleColor(ImGuiCol_Text, p.gold);
            ImGui::TextWrapped("%s", line.c_str());
            ImGui::PopStyleColor();
        }
        if (g_stats.runs.empty()) {
            ck::hint(p, "No finishes");
        } else if (ImGui::BeginTable("##runs", narrow ? 3 : 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit,
                                     ImVec2(0, 220.0f * s))) {
            ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 90.0f * s);
            ImGui::TableSetupColumn("vs PB", ImGuiTableColumnFlags_WidthFixed, 80.0f * s);
            if (!narrow) ImGui::TableSetupColumn("Respawns", ImGuiTableColumnFlags_WidthFixed, 80.0f * s);
            ImGui::TableSetupColumn("When", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupScrollFreeze(0, 1);
            {
                const char* heads[] = {"TIME", "VS PB", "RESPAWNS", "WHEN"};
                const bool right[] = {true, true, false, false};
                if (narrow) tableHeads(heads + (0), right, 2), ImGui::TableSetColumnIndex(2), ImGui::TextUnformatted("WHEN");
                else tableHeads(heads, right, 4);
            }
            for (size_t k = g_stats.runs.size(); k-- > 0;) {
                const wrh::RunRecord& r = g_stats.runs[k];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const bool isPb = r.time == g_stats.pbTime();
                ImGui::PushStyleColor(ImGuiCol_Text, isPb ? p.gold : p.text);
                ImGui::PushFont(ck::font(g_host, 2));
                rightAligned(fmtTime(r.time).c_str());
                ImGui::PopFont();
                ImGui::PopStyleColor();
                ImGui::TableNextColumn();
                const int d = r.time - g_stats.pbTime();
                ImGui::PushStyleColor(ImGuiCol_Text, d <= 0 ? p.aheadGain : p.text2);
                ImGui::PushFont(ck::font(g_host, 2));
                rightAligned(fmtDelta(d).c_str());
                ImGui::PopFont();
                ImGui::PopStyleColor();
                if (!narrow) {
                    ImGui::TableNextColumn();
                    if (r.respawns >= 0) ImGui::Text("%d", r.respawns);
                    else ImGui::TextDisabled("-");
                }
                ImGui::TableNextColumn();
                char when[32] = "-";
                const time_t t = static_cast<time_t>(r.at);
                tm lt;
                if (r.at > 0 && localtime_s(&lt, &t) == 0) strftime(when, sizeof(when), narrow ? "%d.%m. %H:%M" : "%Y-%m-%d %H:%M", &lt);
                ImGui::TextUnformatted(when);
            }
            ImGui::EndTable();
        }
    } else {
        ck::hint(p, "No map");
    }
    ImGui::Dummy(ImVec2(0, 2.0f * s));
    slantHeading("All maps", ImGui::GetContentRegionAvail().x, 0.7f, ImGui::GetColorU32(p.accent2));
    if (!g_allMapsLoaded) loadAllMaps();
    if (g_allMaps.empty()) {
        ck::hint(p, "None");
    } else if (ImGui::BeginTable("##maps", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit, ImVec2(0, 180.0f * s))) {
        ImGui::TableSetupColumn("Map", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("PB", ImGuiTableColumnFlags_WidthFixed, 90.0f * s);
        ImGui::TableSetupColumn("Runs", ImGuiTableColumnFlags_WidthFixed, 50.0f * s);
        ImGui::TableSetupColumn(narrow ? "Fin." : "Finishes", ImGuiTableColumnFlags_WidthFixed, (narrow ? 44.0f : 70.0f) * s);
        ImGui::TableSetupScrollFreeze(0, 1);
        {
            const char* heads[] = {"MAP", "PB", "RUNS", narrow ? "FIN." : "FINISHES"};
            const bool right[] = {false, true, false, false};
            tableHeads(heads, right, 4);
        }
        for (const MapRow& m : g_allMaps) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            slantCell(m.name, ImGui::GetColorU32(p.text));
            ImGui::TableNextColumn();
            ImGui::PushFont(ck::font(g_host, 2));
            rightAligned(fmtTime(m.pb).c_str());
            ImGui::PopFont();
            ImGui::TableNextColumn();
            ImGui::Text("%d", m.attempts);
            ImGui::TableNextColumn();
            ImGui::Text("%d", m.finishes);
        }
        ImGui::EndTable();
    }
}

// ---------------------------------------------------------------- Race the record
// The cached TMX record replay is copied to <user folder>\Tracks\Replays\Downloaded\ and handed to the game with the
// host's play_map_file. TMNF/TMUF: what a double-click on the file does, the game asks "Play against / Watch". ESWC,
// Sunrise, Original: the host runs the Replays menu's own path (select, Ok, Play) and the race starts by itself. In a
// solo race the race is left first (return_to_menu) and the file is handed over once the main menu is back.
// TMNF/TMUF: main menu only. The host has no safe way out of a race there: its old return_to_menu pressed the race's
// quit button, the game opened the puzzle editor and crashed in TMUnlimiter (my test 2026-11-24).
struct RaceReq {
    bool pending = false;
    std::wstring file;
    uint64_t until = 0;
    uint64_t retryAt = 0; // the main menu is there but still busy (ESWC/Sunrise/Original): try again from then on
};
RaceReq g_race;
std::string g_raceStatus;
constexpr uint64_t kRaceWaitMs = 15000;

// The last map with a known UID: in the main menu no map is loaded, and with Competition Patch the button only
// works there, so it offers the map driven last.
std::string g_raceUid, g_raceMapName;

std::wstring recordCachePath() {
    if (g_haveMap && g_uidKnown && !g_stats.uid.empty()) {
        g_raceUid = g_stats.uid;
        g_raceMapName = g_mapName;
    }
    if (g_raceUid.empty()) return std::wstring();
    return dataFolder() + L"records\\" + horizon::wide(wrh::fileKey(g_raceUid)) + L".Replay.Gbx";
}

bool canRaceRecord() {
    if (!g_forever || !g_host || !g_host->play_map_file || !g_host->return_to_menu || !g_host->get_game_state || !g_host->is_online) return false;
    const HorizonGameInfo* gi = g_host->game_info();
    if (!gi || !gi->user_folder || !*gi->user_folder) return false;
    const std::wstring c = recordCachePath();
    return !c.empty() && horizon::fileExists(c);
}

// TMNF/TMUF, host ABI 1.6: the replay's ghost can go into the running solo race (play_map_file + HORIZON_PLAY_ADD_GHOST).
bool canAddGhost() { return g_forever && ck::abiAtLeast(g_host, 6) && g_host->play_map_file; }

wrh::RaceButton raceButtonNow() {
    return wrh::raceButton(g_host->is_online() != 0, GetModuleHandleW(L"TMCompPatch.dll") != nullptr, g_host->get_game_state(), g_forever,
                           canAddGhost(), g_race.pending);
}

// "" when the button works, else why it does not.
const char* raceRecordBlocked() { return raceButtonNow().why; }

// The replay is only saved in Replays > Downloaded: the player opens it there (the way before the host could start it).
void savedOnly() {
    g_raceStatus = "Saved to Replays > Downloaded. Open it there and pick Play against.";
    ck::toast(g_host, HORIZON_TOAST_OK, "Saved to Replays > Downloaded", "Open it there and pick Play against.", HZ_ICON_FLAG);
}

void handOverRecord() {
    g_race.pending = false;
    g_race.retryAt = 0;
    const HorizonResult r = g_host->play_map_file(g_host->plugin, horizon::utf8(g_race.file).c_str(), 0);
    g_host->log(g_host->plugin, HORIZON_LOG_INFO, "race the record: play_map_file -> %d", r);
    // ESWC, Sunrise, Original right after leaving a race: the main menu is there, but the menus still settle (TMO
    // 2026-11-26: refused once, then "Go to the main menu first" although the player was in it). Again every 0.5 s
    // until the wait for the menu runs out.
    if (r == HORIZON_ERR_WRONG_STATE && !g_forever && g_race.until && clockMs() < g_race.until &&
        g_host->get_game_state() == HORIZON_STATE_MAIN_MENU) {
        g_race.pending = true;
        g_race.retryAt = clockMs() + 500;
        g_raceStatus = "Starting the race against the replay...";
        return;
    }
    if (r == HORIZON_OK) {
        g_raceStatus = g_forever ? "Handed to the game. Close this menu and pick Play against." : "Starting the race against the replay.";
    } else if (r == HORIZON_ERR_BLOCKED_ONLINE) {
        g_raceStatus = "Not while online or in a Competition Patch race.";
    } else if (r == HORIZON_ERR_WRONG_STATE) {
        g_raceStatus = g_forever ? "The game is not in the main menu." : "Go to the main menu first.";
    } else if (!g_forever) {
        savedOnly(); // an older host, an exe it does not know, or the game did not list the file: the file is in Downloaded
    } else {
        g_raceStatus = "The game did not take the replay (" + std::to_string(r) + ").";
    }
}

std::wstring replaysFolder();

// True when the host can start a replay on this game (it has the calls; an older host refuses the replay with an error
// and the file stays saved in Replays\Downloaded).
bool canHandOver() { return g_host->play_map_file && g_host->return_to_menu && g_host->get_game_state && g_host->is_online; }

// Hands a replay file to the game (TMNF/TMUF: the game asks "Play against / Watch"; ESWC, Sunrise, Original: the host
// starts the race itself). On the old games the file is saved in Replays\Downloaded first and stays the fallback.
void startRaceFile(const std::wstring& cached, const std::string& mapName) {
    g_raceStatus.clear();
    ck::Replay rep;
    std::string err;
    if (!ck::readReplayHeader(cached, rep, err)) {
        g_raceStatus = "Record replay unreadable.";
        return;
    }
    const std::string file = wrh::replayFileName(ck::stripCodes(mapName), ck::stripCodes(rep.driver));
    std::wstring dir;
    if (g_forever) {
        const HorizonGameInfo* gi = g_host->game_info();
        dir = horizon::wide(gi->user_folder) + L"Tracks\\Replays\\Downloaded\\";
    } else {
        const std::wstring folder = replaysFolder();
        if (!folder.empty()) dir = folder + L"Downloaded\\";
    }
    const std::wstring dest = dir + horizon::wide(file);
    if (dir.empty() || !horizon::ensureDir(dir) || !CopyFileW(cached.c_str(), dest.c_str(), FALSE)) {
        g_raceStatus = g_forever ? "Could not copy the replay." : "Could not save the replay.";
        return;
    }
    if (!g_forever && !canHandOver()) {
        savedOnly();
        return;
    }
    // Checked again here: a TMX top download ends a moment after the click, the player may be in a race by then.
    // Online, in the editor, while loading (and on TMNF/TMUF anywhere but the main menu) the file stays saved.
    const char* why = raceRecordBlocked();
    if (*why) {
        g_raceStatus = why;
        ck::toast(g_host, HORIZON_TOAST_WARN, "Saved to Replays > Downloaded", why, HZ_ICON_FLAG);
        return;
    }
    g_race.file = dest;
    const int gs = g_host->get_game_state();
    if (gs == HORIZON_STATE_MAIN_MENU) {
        g_race.until = clockMs() + kRaceWaitMs; // a busy menu is tried again until then
        handOverRecord();
    } else if (gs == HORIZON_STATE_SOLO_RACE || gs == HORIZON_STATE_END_RACE) {
        const HorizonResult r = g_host->return_to_menu(g_host->plugin);
        if (r == HORIZON_OK) {
            g_race.pending = true;
            g_race.until = clockMs() + kRaceWaitMs;
            g_raceStatus = "Leaving the race...";
        } else {
            g_raceStatus = r == HORIZON_ERR_BLOCKED_ONLINE      ? "Not while online or in a Competition Patch race."
                           : r == HORIZON_ERR_NOT_SUPPORTED ? "Go to the main menu first."
                                                            : "Could not leave the race.";
        }
    } else {
        g_raceStatus = "Go to the main menu first.";
    }
}

// In a TMNF/TMUF solo race: the replay's ghost joins this race (no trip to the menu). The host copies the file and checks
// the map with the game's own identifiers; the UID check here only saves the call. The ghost becomes the split target.
void addGhostFile(const std::wstring& file, const std::string& name, long long replayId) {
    ck::Replay rep;
    std::string err;
    if (!ck::readReplay(file, rep, err)) {
        g_raceStatus = "Replay unreadable.";
        return;
    }
    if (!g_haveMap || !g_uidKnown || rep.mapUid != g_stats.uid) {
        g_raceStatus = "Replay of another map.";
        return;
    }
    const HorizonResult r = g_host->play_map_file(g_host->plugin, horizon::utf8(file).c_str(), HORIZON_PLAY_ADD_GHOST);
    g_host->log(g_host->plugin, HORIZON_LOG_INFO, "add ghost %s: play_map_file -> %d", horizon::utf8(file).c_str(), r);
    if (r == HORIZON_OK || r == HORIZON_OK_GHOST_AT_RESTART) {
        const std::string label = name.empty() ? std::string("Ghost") : name;
        setTargetFromReplay(rep, label);
        wrh::ghostAdded(&g_raced, label, rep.raceTime, rep.checkpoints, replayId, r == HORIZON_OK);
        g_racedTimer = 0;
        g_raceStatus = r == HORIZON_OK ? "Ghost added." : "Ghost at next restart.";
        ck::toast(g_host, HORIZON_TOAST_OK, r == HORIZON_OK ? "Ghost added" : "Ghost at next restart", label.c_str(), HZ_ICON_FLAG);
    } else {
        g_raceStatus = r == HORIZON_ERR_WRONG_MAP        ? "Replay of another map."
                       : r == HORIZON_ERR_BLOCKED_ONLINE ? "Not while online or with Competition Patch."
                       : r == HORIZON_ERR_WRONG_STATE    ? "Only in a solo race (8 ghosts at most)."
                       : r == HORIZON_ERR_NOT_SUPPORTED  ? "This game version cannot add ghosts."
                                                         : "The game did not take the ghost (" + std::to_string(r) + ").";
    }
}

void startRaceRecord() {
    if (raceButtonNow().action == wrh::RaceAction::AddGhost) {
        const std::wstring c = recordCachePath();
        if (!c.empty()) {
            ck::Replay h;
            std::string err;
            addGhostFile(c, wrh::ghostLabel(1, ck::readReplayHeader(c, h, err) ? ck::stripCodes(h.driver) : std::string()), 0);
        }
        return;
    }
    startRaceFile(recordCachePath(), g_raceMapName);
}

// ---- race against a row of the TMX top list
// The replay of a row is downloaded once (records\top\<replay id>.Replay.Gbx) and then goes the same way as the record.
struct TopDownload {
    bool busy = false;
    wrh::TopEntry entry;
    std::string uid, map;
};
TopDownload g_dl;

std::wstring topReplayPath(long long id) {
    // replay ids of another exchange (TMNF-X in United) get its code: the ids of two exchanges can be the same
    const std::wstring tag = g_sites.empty() || g_topSite.empty() || g_topSite == g_sites[0] ? L"" : horizon::wide(g_topSite) + L"-";
    return dataFolder() + L"records\\top\\" + tag + std::to_wstring(id) + L".Replay.Gbx";
}

// Makes the replay the split target of its map (when the target is "TMX record") and hands it to the game.
void raceTopFile(const wrh::TopEntry& e, const std::string& uid, const std::string& map) {
    const std::wstring f = topReplayPath(e.replayId);
    ck::Replay full;
    std::string err;
    if (ck::readReplay(f, full, err) && full.mapUid == uid && setting("Target", kTargetTmx) == kTargetTmx) {
        g_chosenUid = uid;
        g_chosenPath = f;
        g_chosenName = "TMX #" + std::to_string(e.rank) + (full.driver.empty() ? std::string() : " (" + ck::stripCodes(full.driver) + ")");
        if (g_haveMap && g_stats.uid == uid) setTargetFromReplay(full, g_chosenName);
    }
    // a TMNF/TMUF solo race: the ghost joins it (checked again: the download ends a moment after the click)
    if (raceButtonNow().action == wrh::RaceAction::AddGhost) {
        addGhostFile(f, wrh::ghostLabel(e.rank, ck::stripCodes(full.driver.empty() ? e.player : full.driver)), e.replayId);
        return;
    }
    startRaceFile(f, map);
}

void HORIZON_CALL onTopReplay(void* user, int32_t status, const char*, const void* body, uint32_t len) {
    const bool current = g_host && reinterpret_cast<uintptr_t>(user) == g_generation;
    const TopDownload dl = g_dl;
    g_dl.busy = false;
    if (!current) return;
    if (status != 200 || !body || !len) {
        g_raceStatus = wrh::replayFailText(status, status == HORIZON_BRIDGE_ERR_RATE_LIMIT, status == HORIZON_BRIDGE_ERR_NOT_CONNECTED);
        return;
    }
    std::vector<unsigned char> bytes(static_cast<const unsigned char*>(body), static_cast<const unsigned char*>(body) + len);
    ck::Replay r;
    std::string err;
    if (!ck::parseReplay(bytes, true, r, err) || r.mapUid != dl.uid) {
        g_raceStatus = err.empty() ? "Replay of another map." : "Replay unreadable.";
        return;
    }
    horizon::ensureDir(dataFolder() + L"records\\top\\");
    if (!horizon::writeFileAtomic(topReplayPath(dl.entry.replayId), std::string(bytes.begin(), bytes.end()))) {
        g_raceStatus = "Could not save the replay.";
        return;
    }
    raceTopFile(dl.entry, dl.uid, dl.map);
}

// True when a row's button works, else why not.
bool topRaceReady(std::string* why) {
    if (g_dl.busy) {
        *why = "Downloading...";
        return false;
    }
    if (!g_host->bridge_request || !ck::abiAtLeast(g_host, 3)) {
        *why = "No launcher bridge.";
        return false;
    }
    if (!g_forever) return true; // at least saves the file (and starts the race when the host can)
    const HorizonGameInfo* gi = g_host->game_info();
    if (!g_host->play_map_file || !g_host->return_to_menu || !g_host->get_game_state || !g_host->is_online || !gi || !gi->user_folder || !*gi->user_folder) {
        *why = "Not available in this host.";
        return false;
    }
    const char* blocked = raceRecordBlocked();
    if (*blocked) {
        *why = blocked;
        return false;
    }
    return true;
}

void raceTopRow(const wrh::TopEntry& e) {
    std::string why;
    if (!topRaceReady(&why)) {
        g_raceStatus = why;
        return;
    }
    g_raceStatus.clear();
    g_dl.entry = e;
    g_dl.uid = g_topUid;
    g_dl.map = g_topMap;
    if (horizon::fileExists(topReplayPath(e.replayId))) {
        raceTopFile(e, g_topUid, g_topMap);
        return;
    }
    const std::string path = wrh::replayPath(g_topSite, g_top.site, e.replayId);
    const HorizonResult hr = g_host->bridge_request(g_host->plugin, "GET", path.c_str(), nullptr, 0, &onTopReplay, reinterpret_cast<void*>(static_cast<uintptr_t>(g_generation)));
    if (hr == HORIZON_OK) g_dl.busy = true;
    else g_raceStatus = "Launcher connection off";
}

// Called every frame: gives up when the menu did not come in time.
void pollRaceRecord() {
    if (g_race.pending && g_race.retryAt && clockMs() >= g_race.retryAt && clockMs() <= g_race.until) {
        handOverRecord();
        return;
    }
    if (g_race.pending && clockMs() > g_race.until) {
        g_race.pending = false;
        g_raceStatus = "The game did not reach the main menu in time.";
    }
}

// ---------------------------------------------------------------- the TMX top panel
// Laid out like the records widget of Trackmania (2020): a slim dark strip on the screen edge, a slanted
// "RECORDS" header, one compact line per time, a small ghost icon at the end of the line.

void HORIZON_CALL drawTop(void*) {
    if (!g_ui) return;
    HorizonImGuiFrame frame(g_host); // a video's frame: its own ImGui context (HORIZON_PANEL_VIDEO, off by default)
    const ck::Palette p = ck::palette(g_host);
    const float s = ck::uiScale(g_host);
    ImFont* body = ck::font(g_host, 0);
    ImFont* title = ck::font(g_host, 1);
    ImFont* mono = ck::font(g_host, 2);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float fs = ImGui::GetFontSize(); // body size
    const float wRank = 28.0f * s, wTime = 68.0f * s, wIcon = 22.0f * s, wName = 122.0f * s;
    const float lineW = wRank + wName + wTime + wIcon;
    const float rowH = std::ceil(fs * 1.3f);
    const float tabW = 16.0f * s;
    ensureTop();
    ImGui::PushID("wrh-top");

    stripBackground(dl);
    // the side the strip hangs on: the screen edge it is closer to; the collapse tab sits on that side
    const bool rightSide = ImGui::GetWindowPos().x + ImGui::GetWindowSize().x * 0.5f > ImGui::GetIO().DisplaySize.x * 0.5f;
    const bool collapsed = setting("TopCollapsed", 0) != 0;
    const ImVec2 top0 = ImGui::GetCursorScreenPos();
    const ck::Look L = ck::look(g_host);
    const bool exchange = ck::exchange(L);
    ImFont* headFont = exchange ? ck::font(L, ck::kFontBold) : title;
    const float headSz = exchange ? std::floor(15.0f * s + 0.5f) : title->FontSize * 0.95f;
    const float headH = std::ceil(headSz * (exchange ? 1.2f : 1.1f)) + std::ceil(fs * 0.9f) + (exchange ? 8.0f : 4.0f) * s;
    // collapse tab (invisible button over the arrow)
    {
        const ImVec2 tabAt(rightSide ? top0.x + (collapsed ? 0.0f : lineW - tabW) : top0.x, top0.y);
        ImGui::SetCursorScreenPos(tabAt);
        const bool hit = ImGui::InvisibleButton("##tab", ImVec2(tabW, collapsed ? headH : headH));
        const bool hov = ImGui::IsItemHovered();
        if (hit) setSetting("TopCollapsed", collapsed ? 0 : 1);
        if (hov) ImGui::SetTooltip("%s", collapsed ? "Show records" : "Hide records");
        // the arrow points at the edge the strip hangs on while open (it folds away there), inwards when collapsed
        const int dir = (rightSide ? 1 : -1) * (collapsed ? -1 : 1);
        chevron(dl, ImVec2(tabAt.x + tabW * 0.5f, tabAt.y + headH * 0.5f), 13.0f * s, dir, ImGui::GetColorU32(hov ? p.text : p.muted), std::fmax(1.0f, 1.6f * s));
        ImGui::SetCursorScreenPos(top0);
    }
    if (collapsed) {
        ImGui::Dummy(ImVec2(tabW, headH));
        ImGui::PopID();
        return;
    }
    // header: bold slanted RECORDS, a small TMX under it (the reference says WORLD there)
    {
        const float tsz = headSz;
        const char* head = "RECORDS";
        const float tw = headFont->CalcTextSizeA(tsz, 1e9f, 0.0f, head).x;
        const float cx = top0.x + lineW * 0.5f;
        slantText(dl, headFont, tsz, ImVec2(cx - tw * 0.5f, top0.y), ImGui::GetColorU32(p.text), head, std::fmax(0.6f, 0.7f * s));
        float subY = top0.y + std::ceil(tsz * 1.05f) + 1.0f * s;
        if (exchange) {
            // the 2 px accent line under the title, over the whole strip
            const float ly = std::floor(top0.y + tsz * 1.2f);
            const float lt = std::fmax(1.0f, std::floor(2.0f * s + 0.5f));
            dl->AddRectFilled(ImVec2(top0.x, ly), ImVec2(top0.x + lineW, ly + lt), ck::u32(p.accent));
            subY = ly + lt + 3.0f * s;
        }
        const char* sub = "TMX";
        const float ssz = fs * 0.82f;
        const float sw = body->CalcTextSizeA(ssz, 1e9f, 0.0f, sub).x;
        slantText(dl, body, ssz, ImVec2(cx - sw * 0.5f, subY), ImGui::GetColorU32(p.text2), sub, std::fmax(0.5f, 0.5f * s));
        ImGui::Dummy(ImVec2(lineW, headH));
    }
    const char* note = nullptr;
    if (g_haveMap && !g_uidKnown) note = "Map UID unknown";
    else if (g_topUid.empty()) note = "No map";
    else if (g_topState == kTopOff) note = "Launcher off";
    else if (g_topState == kTopLoading || g_topState == kTopIdle) note = "Loading...";
    else if (g_topState == kTopFailed) note = g_topMsg.empty() ? "No answer from TMX" : g_topMsg.c_str();
    else if (!g_top.found) note = "No TMX times";
    if (note) {
        ImGui::PushStyleColor(ImGuiCol_Text, p.text2);
        ImGui::TextUnformatted(note);
        ImGui::PopStyleColor();
        ImGui::PopID();
        return;
    }
    const int pb = (g_haveMap && g_stats.uid == g_topUid) ? g_stats.pbTime() : -1;
    std::string why;
    const bool canRace = topRaceReady(&why);
    const float monoSz = mono->FontSize;
    // the row whose ghost I added to this race: lit icon and a soft band; yellow while it only starts at the next run
    const int racedRow = (g_haveMap && g_stats.uid == g_topUid) ? wrh::ghostTopRow(g_raced, g_top) : -1;
    const bool racedPending = g_raced.state == wrh::GhostState::Pending;
    const float iconH = rowH * 0.74f;
    const float padX = 4.0f * s;
    const ImU32 eyeCol = boxDark();
    for (size_t i = 0; i < g_top.entries.size(); i++) {
        const wrh::TopEntry& e = g_top.entries[i];
        const bool raced = static_cast<int>(i) == racedRow;
        ImGui::PushID(static_cast<int>(i));
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const ImVec2 iconBox(at.x + lineW - wIcon, at.y);
        // the action: a click on the ghost icon adds that ghost (the lit one is in the race already)
        ImGui::SetCursorScreenPos(iconBox);
        bool hit = false, hov = false;
        if (raced) {
            ImGui::InvisibleButton("##race", ImVec2(wIcon, rowH));
            hov = ImGui::IsItemHovered();
            if (hov) ImGui::SetTooltip("%s", racedPending ? "Next run" : "Racing");
        } else {
            ImGui::BeginDisabled(!canRace);
            hit = ImGui::InvisibleButton("##race", ImVec2(wIcon, rowH));
            ImGui::EndDisabled();
            hov = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
            if (hov)
                ImGui::SetTooltip("%s", !canRace                                             ? why.c_str()
                                        : raceButtonNow().action == wrh::RaceAction::AddGhost ? "Add this ghost"
                                        : g_forever || canHandOver()                            ? "Race this replay"
                                                                                                 : "Save this replay");
        }
        ImGui::SetCursorScreenPos(at);
        ImGui::Dummy(ImVec2(lineW, rowH));
        if (raced) rowBand(dl, at, lineW, rowH, padX, racedPending ? ck::u32(p.warn, 0.20f) : ck::u32(p.widgetGhost));
        else if (hov && canRace) rowBand(dl, at, lineW, rowH, padX, ck::u32(ImVec4(1.0f, 1.0f, 1.0f, 0.055f)));
        const float ty = at.y + (rowH - fs) * 0.5f;
        const ImU32 rankCol = ImGui::GetColorU32(e.rank == 1 ? p.gold : p.text2);
        dl->AddText(body, fs * 0.92f, ImVec2(at.x, ty + fs * 0.04f), rankCol, std::to_string(e.rank).c_str());
        const std::string name = upperAscii(ck::stripCodes(e.player).empty() ? std::string("?") : ck::stripCodes(e.player));
        const std::string shown = cutToWidth(body, fs * 0.92f, name, wName - 6.0f * s);
        slantText(dl, body, fs * 0.92f, ImVec2(at.x + wRank, ty + fs * 0.04f), ImGui::GetColorU32(raced ? p.text : p.text), shown.c_str(), 0.35f * s);
        const std::string time = fmtTime(e.time);
        const float tw = mono->CalcTextSizeA(monoSz, 1e9f, 0.0f, time.c_str()).x;
        dl->AddText(mono, monoSz, ImVec2(at.x + wRank + wName + wTime - tw - 4.0f * s, at.y + (rowH - monoSz) * 0.5f + 1.5f * s),
                    ImGui::GetColorU32(pb > 0 && e.time >= pb ? p.muted : p.text), time.c_str());
        // the ghost icon
        const ImVec2 ic(iconBox.x + wIcon * 0.5f, at.y + rowH * 0.5f);
        const float th = std::fmax(1.0f, 1.3f * s);
        if (raced) ghostIcon(dl, ic, iconH, ImGui::GetColorU32(racedPending ? p.warn : p.aheadGain), true, eyeCol, th);
        else ghostIcon(dl, ic, iconH, ImGui::GetColorU32(!canRace ? ImVec4(p.muted.x, p.muted.y, p.muted.z, 0.45f) : hov ? p.text : p.text2), false, eyeCol, th);
        if (hit) raceTopRow(e);
        ImGui::PopID();
    }
    // you: the PB and the place it would have among the TMX times, highlighted like the own record in the game
    {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(lineW, rowH));
        rowBand(dl, at, lineW, rowH, padX, ck::u32(p.widgetYou)); // my own row: Stadium orange, Exchange the game's colour
        const float ty = at.y + (rowH - fs) * 0.5f;
        const ImU32 white = ImGui::GetColorU32(p.text);
        dl->AddText(body, fs * 0.92f, ImVec2(at.x, ty + fs * 0.04f), white, wrh::rankText(wrh::rankAmong(g_top, pb)).c_str());
        slantText(dl, body, fs * 0.92f, ImVec2(at.x + wRank, ty + fs * 0.04f), white, "YOU", 0.35f * s);
        const std::string time = pb > 0 ? fmtTime(pb) : "-";
        const float tw = mono->CalcTextSizeA(monoSz, 1e9f, 0.0f, time.c_str()).x;
        dl->AddText(mono, monoSz, ImVec2(at.x + wRank + wName + wTime - tw - 4.0f * s, at.y + (rowH - monoSz) * 0.5f + 1.5f * s), white, time.c_str());
    }
    const std::string line = g_dl.busy ? std::string("Downloading...") : g_raceStatus;
    if (!line.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, p.muted);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + lineW);
        ImGui::TextUnformatted(line.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }
    ImGui::PopID();
}

// ---------------------------------------------------------------- replay picker (Settings)
std::wstring replaysFolder() {
    const HorizonGameInfo* gi = g_host->game_info();
    if (!gi) return std::wstring();
    if ((gi->game & HORIZON_GAME_FOREVER) && gi->user_folder && *gi->user_folder) return horizon::wide(gi->user_folder) + L"Tracks\\Replays\\";
    return horizon::wide(gi->game_folder ? gi->game_folder : "") + L"GameData\\Tracks\\Replays\\";
}

void scanReplays(std::wstring folder, std::string uid) {
    std::vector<ReplayEntry> found;
    std::vector<std::wstring> dirs{folder};
    size_t files = 0;
    while (!dirs.empty() && files < 4000) {
        const std::wstring d = dirs.back();
        dirs.pop_back();
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((d + L"*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            const std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (dirs.size() < 200) dirs.push_back(d + name + L"\\");
                continue;
            }
            if (name.size() < 11 || _wcsicmp(name.c_str() + name.size() - 11, L".replay.gbx") != 0) continue;
            files++;
            ck::Replay r;
            std::string err;
            if (ck::readReplayHeader(d + name, r, err) && r.mapUid == uid)
                found.push_back(ReplayEntry{d + name, ck::stripCodes(r.driver), horizon::utf8(name), r.raceTime});
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(found.begin(), found.end(), [](const ReplayEntry& a, const ReplayEntry& b) { return a.time < b.time; });
    std::lock_guard<std::mutex> lock(g_pickMutex);
    g_picked = std::move(found);
    g_scanning = false;
}

void startScan() {
    if (g_scanning || !g_uidKnown) return;
    if (g_scanThread.joinable()) g_scanThread.join();
    g_scanning = true;
    g_scanUid = g_stats.uid;
    g_scanThread = std::thread(scanReplays, replaysFolder(), g_scanUid);
}

// Splits and the run widgets (Checkpoints, Respawns, No respawns). Only on a map (host 0.3.4; older hosts ignore ON_MAP);
// in replays only where a replay's run is read (g_runInRace false: while pollReplay finds one), else
// HORIZON_PANEL_IN_RACE hides them there (host 0.4.3). In videos by default (ABI 1.13). Registered again when that changes
// (the host keeps each widget's place and options).
void registerRunPanels() {
    if (!ck::abiAtLeast(g_host, 2) || !g_host->register_panel) return;
    const uint32_t flags = HORIZON_PANEL_HUD | HORIZON_PANEL_SQUARE | HORIZON_PANEL_ON_MAP | (g_runInRace ? HORIZON_PANEL_IN_RACE : 0u) |
                           HORIZON_PANEL_VIDEO | HORIZON_PANEL_VIDEO_ON;
    HorizonPanelDef d = {};
    d.size = sizeof(d);
    d.key = "splits";
    d.title = "Splits";
    d.icon = HZ_ICON_TIMER;
    d.flags = flags;
    d.draw = &drawSplits;
    d.default_x = 0.70f; // the detailed table is about 480 px wide
    d.default_y = 0.22f;
    g_host->register_panel(g_host->plugin, &d);
    // the run widgets, each on its own (the host moves a 0.4.x "run" widget's place to the three, stacked)
    struct RunPanel {
        const char* key;
        const char* title;
        void(HORIZON_CALL* draw)(void*);
        float y;
    };
    const RunPanel runs[] = {{"run-cp", "Checkpoints", &drawRunCp, 0.10f}, {"run-respawns", "Respawns", &drawRunRespawns, 0.14f},
                             {"run-clean", "No respawns", &drawRunClean, 0.18f}};
    for (const RunPanel& r : runs) {
        d.key = r.key;
        d.title = r.title;
        d.icon = HZ_ICON_TIMER;
        d.flags = flags;
        d.default_bg = 55; // own background by default, like the records strip
        d.draw = r.draw;
        d.default_x = 0.70f;
        d.default_y = r.y;
        g_host->register_panel(g_host->plugin, &d);
    }
}

// The run widgets in replays: registered without IN_RACE while a replay's run is shown (outside a replay IN_RACE changes
// nothing). On screen only (DrawOverlay), never while the host draws a video frame.
void syncRunPanels() {
    const bool inRace = !g_replayOn;
    if (inRace == g_runInRace) return;
    g_runInRace = inRace;
    registerRunPanels();
}

} // namespace

// ---------------------------------------------------------------- exports
extern "C" {

HORIZON_EXPORT const HorizonPluginInfo* HORIZON_CALL HorizonPlugin_Info(void) {
    static const HorizonPluginInfo info = {HORIZON_ABI,
                                           "wr-hunter",
                                           "WR Hunter",
                                           "0.2.3",
                                           HORIZON_GAME_ALL,
                                           HORIZON_CAP_MENU | HORIZON_CAP_OVERLAY | HORIZON_CAP_GAME_EVENTS,
                                           HORIZON_FLAG_ONLINE_OK | HORIZON_FLAG_LIVE_TOGGLE,
                                           "cheatoskar",
                                           "Splits against your PB and the TMX record.",
                                           HORIZON_ABI_MINOR};
    return &info;
}

HORIZON_EXPORT int32_t HORIZON_CALL HorizonPlugin_Init(const HorizonHostApi* host) {
    if (!host || host->abi != HORIZON_ABI) return 1;
    g_host = host;
    // a fresh start (the DLL stays loaded when the plugin is switched off and on, or between test runs)
    g_ids = ck::IdTable();
    g_idsTried = false;
    g_uidOffset = -1;
    g_haveMap = false;
    g_mapName.clear();
    g_stats = wrh::MapStats();
    g_dirty = false;
    g_live.clear();
    g_runState = 0;
    g_nowMs = -1;
    g_target = wrh::Comparison();
    g_targetStatus.clear();
    g_allMapsLoaded = false;
    g_topState = kTopIdle;
    g_top = wrh::TopList();
    g_topUid.clear();
    g_topMsg.clear();
    g_dl.busy = false;
    g_chosenPath.clear();
    g_raced = wrh::RaceGhost();
    g_enabled = true;
    g_ui = horizon_imgui_attach(host);
    if (!g_ui) host->log(host->plugin, HORIZON_LOG_WARN, "Dear ImGui version differs from the host: no widget");
    g_forever = ck::isForever(host);
    g_sites = ck::lookupSites(ck::siteCode(host));
    {
        std::string list;
        for (const std::string& s : g_sites) list += (list.empty() ? "" : ", ") + s;
        host->log(host->plugin, HORIZON_LOG_INFO, "TMX records: %s (%s)", list.c_str(),
                  ck::gameVariant(host) == HORIZON_VARIANT_UNITED ? "United Forever" : ck::gameVariant(host) == HORIZON_VARIANT_NATIONS ? "Nations Forever" : "the game's own");
    }
    const bool reflect = ck::liveReflectInit(host);
    std::string missing;
    const ck::Layout L = ck::resolveLayout(g_forever ? ck::Engine::Forever : ck::Engine::Legacy, &ck::liveOffset, &missing);
    g_reader.reset(new ck::Reader(L));
    g_replay.reset();
    g_replayOn = false;
    g_replayGhost = 0;
    g_replayCps.clear();
    g_runInRace = true;
    g_videoSerial = 0;
    if (g_forever && reflect) {
        // replays: the watched ghost's run (without the class names any readable object would pass as a clip viewer)
        std::string rmissing;
        g_replay.reset(new ck::ReplayWatcher(ck::replayLayout(&ck::liveOffset, &rmissing)));
        host->log(host->plugin, HORIZON_LOG_INFO, "replays: the run widgets follow the replay's ghost; %s", rmissing.c_str());
    } else if (reflect) {
        // ESWC, Sunrise, Original: the replay's clock from the exe's code (client-common/legacyreplay.h)
        const HorizonGameInfo* gi = host->game_info ? host->game_info() : nullptr;
        std::string rlog;
        const ck::LegacyReplayLayout LL = gi ? ck::legacyReplayLayout(g_mem, &ck::liveOffset, gi->exe_timestamp, gi->exe_base, &rlog)
                                             : ck::LegacyReplayLayout();
        if (LL.ok) g_replay.reset(new ck::ReplayWatcher(LL));
        host->log(host->plugin, HORIZON_LOG_INFO, "replays: %s", gi ? rlog.c_str() : "no game info: the run widgets stay hidden in replays");
    }
    host->log(host->plugin, HORIZON_LOG_INFO, "times from %s; reflection %s; %s",
              g_forever ? "the player's checkpoint list (read only, once a frame)" : "the host's checkpoint events", reflect ? "ready" : "not available",
              missing.c_str());
    host->subscribe(host->plugin, HORIZON_EVENT_BIT(HORIZON_EVENT_MAP_LOADED) | HORIZON_EVENT_BIT(HORIZON_EVENT_RACE_START) |
                                      HORIZON_EVENT_BIT(HORIZON_EVENT_CHECKPOINT) | HORIZON_EVENT_BIT(HORIZON_EVENT_FINISH) |
                                      HORIZON_EVENT_BIT(HORIZON_EVENT_RESPAWN) | HORIZON_EVENT_BIT(HORIZON_EVENT_MENU_ENTERED));
    if (ck::abiAtLeast(host, 2) && host->register_panel) {
        registerRunPanels();
        HorizonPanelDef d = {};
        d.size = sizeof(d);
        d.key = "tmx-top";
        d.title = "TMX top";
        d.icon = HZ_ICON_TROPHY;
        // in videos if the player wants it (ABI 1.13; off by default)
        d.flags = HORIZON_PANEL_HUD | HORIZON_PANEL_SQUARE | HORIZON_PANEL_ON_MAP | HORIZON_PANEL_VIDEO;
        d.default_bg = 55; // a clean strip on the left by default; "Own background" changes it (host 0.3.4)
        d.draw = &drawTop;
        d.default_x = 0.0001f; // a strip glued to the left edge (0 would mean "unset"), like the records widget of TrackMania 2020
        d.default_y = 0.32f;
        host->register_panel(host->plugin, &d);
        d.default_bg = 0;
        d.key = "history";
        d.title = "History";
        d.icon = HZ_ICON_SCROLL_TEXT;
        d.flags = HORIZON_PANEL_MENU_PAGE;
        d.draw = &drawHistory;
        d.default_x = 0.30f;
        d.default_y = 0.20f;
        d.default_w = 0.40f;
        d.default_h = 0.55f;
        host->register_panel(host->plugin, &d);
    }
    g_generation++;
    return 0;
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_Shutdown(void) {
    g_replay.reset();
    save();
    g_generation++;
    if (g_scanThread.joinable()) g_scanThread.join();
    g_reader.reset();
    g_host = nullptr;
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_SetEnabled(int32_t enabled) {
    g_enabled = enabled != 0;
    if (!g_enabled) save();
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_OnEvent(const HorizonEvent* e) {
    if (!g_host || !e || !g_enabled) return;
    switch (e->type) {
    case HORIZON_EVENT_MAP_LOADED: loadMap(e); break;
    case HORIZON_EVENT_RACE_START:
        startRun();
        wrh::ghostRunStarted(&g_raced);
        break;
    case HORIZON_EVENT_CHECKPOINT:
        if (!g_forever) onCheckpointEvent(e->time_ms);
        break;
    case HORIZON_EVENT_RESPAWN:
        g_respawns = e->respawns;
        if (g_runState == 1) {
            if (g_forever) pollForever();
            const int t = raceNowMs();
            if (t >= 0) g_respawnAt.push_back(t);
        }
        break;
    case HORIZON_EVENT_FINISH:
        if (e->is_local_player) {
            if (g_forever) pollForever(); // splits up to the finish first
            // events of the finish line itself (the hook may fire there too) are not a checkpoint
            else if (g_runState == 1 && !g_live.empty() && g_cpEvents.justTaken(clockMs())) g_live.pop_back();
            finishRun(e->time_ms, e->respawns >= 0 ? e->respawns : g_respawns);
        }
        break;
    case HORIZON_EVENT_MENU_ENTERED:
        save();
        if (g_race.pending) handOverRecord();
        g_raced = wrh::RaceGhost(); // the race and its ghost list are gone
        g_runState = 0;
        g_live.clear();
        g_cpEvents.clear();
        break;
    default: break;
    }
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_DrawOverlay(void) {
    if (!g_host || !g_enabled) return;
    pollForever();
    pollReplay();
    syncRunPanels();
    pollGhost();
    pollRaced();
    pollRaceRecord();
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_DrawMenu(void) {
    if (!g_ui || !g_host) return;
    const ck::Palette p = ck::palette(g_host);
    ck::sectionHeading(g_host, "Display", true);
    int layout = setting("Layout", 0);
    static const char* kLayouts[] = {"Compact", "Detailed"};
    if (ck::segmentedRow(g_host, "Layout", &layout, kLayouts, 2)) setSetting("Layout", layout);
    bool sob = setting("ShowSob", 1) != 0, resets = setting("ShowResets", 1) != 0, toast = setting("PbToast", 1) != 0;
    if (ck::switchRow(g_host, "Sum of best", &sob)) setSetting("ShowSob", sob ? 1 : 0);
    if (ck::switchRow(g_host, "Runs and resets", &resets)) setSetting("ShowResets", resets ? 1 : 0);
    if (ck::switchRow(g_host, "PB toast", &toast, "Toast after a new PB.")) setSetting("PbToast", toast ? 1 : 0);

    ck::sectionHeading(g_host, "Target");
    const int target = setting("Target", kTargetTmx);
    {
        const char* names[] = {"PB only", "TMX record", "Race ghost", "Replay file"};
        const char* shown[4];
        int ids[4], n = 0, cur = 0;
        for (int i = 0; i < 4; i++) {
            if (i == kTargetGhost && !g_forever) continue;
            if (i == target) cur = n;
            shown[n] = names[i];
            ids[n++] = i;
        }
        std::string status;
        if (!g_targetStatus.empty()) status = g_targetStatus;
        else if (!g_target.splits.empty())
            status = g_target.name + ": " + fmtTime(g_target.time) + ", " + std::to_string(g_target.splits.size()) + " splits";
        if (ck::comboRow(g_host, "Compare with", &cur, shown, n, "TMX record: via TM Horizon. Race ghost: fastest ghost in the race.", status.c_str())) {
            setSetting("Target", ids[cur]);
            refreshTarget();
        }
    }
    if (target == kTargetTmx && g_uidKnown && ck::buttonRow(g_host, "TMX record", "Reload")) {
        DeleteFileW((dataFolder() + L"records\\" + horizon::wide(wrh::fileKey(g_stats.uid)) + L".Replay.Gbx").c_str());
        g_chosenPath.clear();
        refreshTarget();
    }
    if (g_uidKnown && ck::buttonRow(g_host, "TMX top", "Reload", "Asks TMX for the fastest times again.", g_topState == kTopLoading ? "Loading..." : nullptr)) refreshTop(true);
    if (target == kTargetFile) {
        if (!g_uidKnown) {
            ck::note(g_host, "Map UID unknown");
        } else {
            if (ck::buttonRow(g_host, "Replays", g_scanning ? "Looking..." : "Find")) startScan();
            std::lock_guard<std::mutex> lock(g_pickMutex);
            const std::string chosen = ck::getString(g_host, "TargetFile", "");
            for (size_t i = 0; i < g_picked.size() && i < 30; i++) {
                const ReplayEntry& r = g_picked[i];
                const std::string label = fmtTime(r.time) + "  " + (r.driver.empty() ? r.file : r.driver) + "##rp" + std::to_string(i);
                if (ImGui::Selectable(label.c_str(), horizon::utf8(r.path) == chosen)) {
                    g_host->set_string(g_host->plugin, "TargetFile", horizon::utf8(r.path).c_str());
                    refreshTarget();
                }
            }
            if (!g_scanning && g_picked.empty()) ck::note(g_host, "No replays found");
        }
    }

    if (canRaceRecord()) {
        const char* why = raceRecordBlocked();
        // In the main menu: the map driven last, by name.
        std::string status;
        if (*why && !g_race.pending) status = why;
        else if (!g_raceStatus.empty()) status = g_raceStatus;
        else if (!g_haveMap) status = ck::stripCodes(g_raceMapName);
        if (ck::buttonRow(g_host, "Race the record", "Start", "Drive against the TMX record ghost.", status.c_str(), *why == 0)) startRaceRecord();
    }

    ck::sectionHeading(g_host, "This map");
    {
        std::string how;
        if (g_haveMap)
            how = std::string(g_uidKnown ? "By UID" : "By name") + "  ·  " +
                  (g_forever ? (g_reader && g_reader->run().cpsFromList ? "CP list" : "CP counter") : "Host events");
        ck::valueRow(g_host, "Map", g_haveMap ? (g_mapName.empty() ? "(no name)" : g_mapName.c_str()) : "No map",
                     g_haveMap ? "Where the stats are kept and the split times come from." : nullptr, how.c_str());
    }
    if (g_haveMap) {
        static bool confirm = false;
        if (!confirm) {
            if (ck::buttonRow(g_host, "Map stats", "Reset")) confirm = true;
        } else {
            ck::rowBegin(g_host, "Delete PB, golds, history?");
            const float s = ck::uiScale(g_host);
            const ck::Look L = ck::look(g_host);
            const float w1 = ck::buttonSize(L, "Delete").x + 8.0f * s, w2 = ck::buttonSize(L, "Keep").x + 8.0f * s;
            ck::rowControl(w1 + w2 + ImGui::GetStyle().ItemSpacing.x, ImGui::GetFrameHeight());
            if (ck::button(L, "Delete", ImVec2(w1, 0))) {
                const std::string key = g_stats.key, uid = g_stats.uid, name = g_stats.name;
                g_stats = wrh::MapStats();
                g_stats.key = key;
                g_stats.uid = uid;
                g_stats.name = name;
                g_dirty = true;
                save();
                confirm = false;
            }
            ImGui::SameLine();
            if (ck::button(L, "Keep", ImVec2(w2, 0))) confirm = false;
            ck::rowEnd(g_host);
        }
    }
    ck::note(g_host, "Splits only  ·  allowed online");
    (void)p;
}

// Test hook (tests\wr_hunter_fakehost.cpp, the preview): "state" -> a one-line summary.
HORIZON_EXPORT int32_t __cdecl HorizonClient_TestHook(const char* cmd, char* out, int32_t outSize) {
    if (!cmd || !g_host) return -1;
    std::string reply;
    if (!strcmp(cmd, "state")) {
        reply = "map=" + g_stats.key + " uid=" + (g_uidKnown ? "1" : "0") + " live=" + std::to_string(g_live.size()) + " run=" + std::to_string(g_runState) +
                " pb=" + std::to_string(g_stats.pbTime()) + " sob=" + std::to_string(wrh::sumOfBest(g_stats)) + " attempts=" +
                std::to_string(g_stats.attempts) + " resets=" + std::to_string(g_stats.resets) + " finishes=" + std::to_string(g_stats.finishes) +
                " target=" + std::to_string(g_target.time) + " targetSplits=" + std::to_string(g_target.splits.size()) + " now=" + std::to_string(g_nowMs) +
                " pbSplits=" + std::to_string(g_stats.pb.size()) + " rows=" + std::to_string(g_rowsShown) + " splits=";
        for (size_t i = 0; i < g_live.size(); i++) reply += (i ? "," : "") + std::to_string(g_live[i]);
    } else if (!strncmp(cmd, "clock ", 6)) {
        g_testClock = static_cast<uint64_t>(strtoull(cmd + 6, nullptr, 10));
        reply = "ok";
    } else if (!strncmp(cmd, "target ", 7)) {
        setSetting("Target", atoi(cmd + 7));
        refreshTarget();
        reply = "ok";
    } else if (!strncmp(cmd, "fakemap ", 8)) {
        // "fakemap <name>|<uid>|<pb ms>": a loaded map without the game (the preview, tests)
        const std::string a = cmd + 8;
        const size_t b1 = a.find('|'), b2 = a.find('|', b1 + 1);
        if (b1 == std::string::npos || b2 == std::string::npos) return -1;
        g_haveMap = true;
        g_mapName = a.substr(0, b1);
        g_uidKnown = true;
        g_stats = wrh::MapStats();
        g_stats.uid = g_stats.key = a.substr(b1 + 1, b2 - b1 - 1);
        const int pbMs = atoi(a.c_str() + b2 + 1);
        if (pbMs > 0) g_stats.pb = {pbMs};
        reply = "ok";
    } else if (!strncmp(cmd, "toplist ", 8)) {
        // "toplist <answer json>": as if the launcher had answered (after fakemap)
        wrh::TopList t;
        if (!wrh::parseTopList(cmd + 8, &t)) return -1;
        g_top = t;
        g_topUid = g_stats.uid;
        g_topMap = g_mapName;
        g_topState = kTopReady;
        reply = "ok";
    } else if (!strncmp(cmd, "topstate ", 9)) {
        g_topState = atoi(cmd + 9);
        g_topUid = g_stats.uid;
        g_topMap = g_mapName;
        g_topMsg = g_topState == kTopFailed ? "No answer from TMX" : "";
        reply = "ok";
    } else if (!strcmp(cmd, "top")) {
        reply = "state=" + std::to_string(g_topState) + " n=" + std::to_string(g_top.entries.size()) + " rank=" + wrh::rankText(wrh::rankAmong(g_top, g_stats.pbTime()));
    } else if (!strncmp(cmd, "fakeghost ", 10)) {
        // "fakeghost <rank> <live 0/1>": the ghost of that TMX top row was added to the race (after toplist); split
        // target with three even checkpoints. "fakeghost 0 0": none.
        int rank = 0, live = 1;
        if (sscanf_s(cmd + 10, "%d %d", &rank, &live) < 1) return -1;
        g_raced = wrh::RaceGhost();
        for (const wrh::TopEntry& e : g_top.entries) {
            if (e.rank != rank) continue;
            const std::vector<int> sp = {e.time / 4, e.time / 2, e.time * 3 / 4, e.time};
            wrh::ghostAdded(&g_raced, wrh::ghostLabel(e.rank, ck::stripCodes(e.player)), e.time, sp, e.replayId, live != 0);
            g_target = wrh::Comparison();
            g_target.name = g_raced.name;
            g_target.time = e.time;
            g_target.splits = sp;
            g_targetStatus.clear();
        }
        reply = "ok";
    } else if (!strncmp(cmd, "fakerun ", 8)) {
        // "fakerun <now ms> <split,split,...>": a run going (the splits panel without the game)
        const char* a = cmd + 8;
        char* end = nullptr;
        g_nowMs = static_cast<int>(strtol(a, &end, 10));
        g_live.clear();
        while (end && *end) {
            while (*end == ' ' || *end == ',') end++;
            if (!*end) break;
            char* next = nullptr;
            const long v = strtol(end, &next, 10);
            if (next == end) return -1;
            g_live.push_back(static_cast<int>(v));
            end = next;
        }
        g_runState = 1;
        reply = "ok";
    } else if (!strncmp(cmd, "fakeruns ", 9)) {
        // "fakeruns <time,time,...>": finished runs in the stats (the history panel without the game)
        const char* a = cmd + 9;
        g_stats.runs.clear();
        while (*a) {
            while (*a == ' ' || *a == ',') a++;
            if (!*a) break;
            char* next = nullptr;
            const long v = strtol(a, &next, 10);
            if (next == a) return -1;
            wrh::RunRecord rec;
            rec.time = static_cast<int>(v);
            rec.at = 1795000000 - static_cast<long long>(g_stats.runs.size()) * 3600;
            rec.respawns = static_cast<int>(g_stats.runs.size() % 3);
            g_stats.runs.push_back(rec);
            a = next;
        }
        if (!g_stats.runs.empty()) {
            int best = g_stats.runs[0].time;
            for (const wrh::RunRecord& r : g_stats.runs) best = std::min(best, r.time);
            g_stats.pb = {best};
        }
        reply = "ok";
    } else if (!strcmp(cmd, "raced")) {
        reply = "state=" + std::to_string(static_cast<int>(g_raced.state)) + " name=" + g_raced.name + " row=" + std::to_string(wrh::ghostTopRow(g_raced, g_top)) +
                " target=" + (racedIsTarget() ? "1" : "0");
    } else if (!strncmp(cmd, "layout ", 7)) {
        setSetting("Layout", atoi(cmd + 7));
        reply = "ok";
    } else {
        return -1;
    }
    if (out && outSize > 0) {
        strncpy_s(out, static_cast<size_t>(outSize), reply.c_str(), _TRUNCATE);
    }
    return static_cast<int32_t>(reply.size());
}

} // extern "C"

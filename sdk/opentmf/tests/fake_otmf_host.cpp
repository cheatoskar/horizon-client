// A stand-in for OpenTMF's plugin host (opentmf_plugin.h, DRAFT rev. 2): every OtmfHostApi entry, recording what the
// plugin does. Linked into one executable with a Horizon plugin and horizon_on_opentmf.h, it loads the plugin through
// otmf_plugin_info / otmf_plugin_init, sends events, draws frames and checks the results. Exit code 0 = passed.
//
// Race data (sdk/opentmf/plugins): a car with inputs, speed, gear and rpm (get_car_state), checkpoint times, two ghosts
// with their checkpoints, a map, canned HTTP answers for TMX (http_request / http_request_sync) and textures. With
// HZOT_FAKE_OUT the data and scripts folders are real folders there; the plugin's test hook is hzot_test_hook (glue).
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#ifdef HZOT_FAKE_OUT
#include <filesystem>
#endif

#include "imgui.h"
#include "opentmf_imgui.h"
#include "opentmf_plugin.h"

extern "C" const OtmfPluginInfo* otmf_plugin_info(void);
extern "C" int32_t otmf_plugin_init(const OtmfHostApi* host, OtmfPluginCallbacks* out);
extern "C" const char* hzot_test_last();
// The plugin's HorizonClient_TestHook (glue file), -1 when it has none.
extern "C" int32_t hzot_test_hook(const char* cmd, char* out, int32_t outSize);

namespace {

int g_fail = 0, g_pass = 0;
void check(bool ok, const std::string& what) {
    if (ok) {
        g_pass++;
        std::printf("  [ok] %s\n", what.c_str());
    } else {
        g_fail++;
        std::printf("  [FAIL] %s\n", what.c_str());
    }
}
bool has(const std::vector<std::string>& v, const std::string& part) {
    for (const auto& s : v)
        if (s.find(part) != std::string::npos) return true;
    return false;
}

OtmfPluginHandle const kHandle = reinterpret_cast<OtmfPluginHandle>(0x1234);
std::vector<std::string> g_log;
std::map<std::string, std::string> g_settings;
std::vector<OtmfPanelDef> g_panels;
std::vector<std::string> g_panelKeys;
std::vector<OtmfToast> g_toasts;
std::vector<std::string> g_toastTitles;
OtmfCallback g_hotkeyCb = nullptr;
void* g_hotkeyUser = nullptr;
uint32_t g_subscribed = 0;
bool g_badHandle = false;
OtmfStyle g_style = {};
OtmfUiMetrics g_metrics = {};
OtmfGameInfo g_game = {};

void h(OtmfPluginHandle p) {
    if (p != kHandle) g_badHandle = true;
}
int g_disableCalls = 0;
std::string g_disableReason;
void disableSelf(OtmfPluginHandle p, const char* reason) {
    h(p);
    g_disableCalls++;
    g_disableReason = reason ? reason : "";
}
void hostLog(OtmfPluginHandle p, int32_t level, const char* text) {
    h(p);
    g_log.push_back(std::to_string(level) + " " + (text ? text : ""));
    std::printf("  log: %s\n", text ? text : "");
}
// Settings work on the main thread only (PLUGIN-API 6.4): from another one the host gives the fallback and stores nothing.
const std::thread::id g_mainThread = std::this_thread::get_id();
bool g_settingsOffMain = false;
bool offMain() {
    if (std::this_thread::get_id() == g_mainThread) return false;
    g_settingsOffMain = true;
    return true;
}
int32_t getString(OtmfPluginHandle p, const char* key, const char* fb, char* out, uint32_t size) {
    h(p);
    offMain();
    auto it = g_settings.find(key);
    const std::string v = it == g_settings.end() ? (fb ? fb : "") : it->second;
    if (out && size) {
        const size_t n = v.size() < size - 1 ? v.size() : size - 1;
        std::memcpy(out, v.data(), n);
        out[n] = 0;
    }
    return static_cast<int32_t>(v.size()); // OpenTMF: the full length (like snprintf)
}
void setString(OtmfPluginHandle p, const char* k, const char* v) {
    h(p);
    if (offMain()) return;
    g_settings[k] = v;
}
int32_t getInt(OtmfPluginHandle p, const char* k, int32_t fb) {
    h(p);
    if (offMain()) return fb;
    auto it = g_settings.find(k);
    return it == g_settings.end() ? fb : std::atoi(it->second.c_str());
}
void setInt(OtmfPluginHandle p, const char* k, int32_t v) {
    h(p);
    if (offMain()) return;
    g_settings[k] = std::to_string(v);
}
float getFloat(OtmfPluginHandle p, const char* k, float fb) {
    h(p);
    auto it = g_settings.find(k);
    return it == g_settings.end() ? fb : static_cast<float>(std::atof(it->second.c_str()));
}
void setFloat(OtmfPluginHandle p, const char* k, float v) {
    h(p);
    g_settings[k] = std::to_string(v);
}
std::string g_dataFolder = "C:/OpenTMF/data/plugins/data/test/";
const char* dataFolder(OtmfPluginHandle p) {
    h(p);
    return g_dataFolder.c_str();
}
void* imguiContext() { return ImGui::GetCurrentContext(); }
int32_t imguiVersion() { return IMGUI_VERSION_NUM; }
void* allocFn(size_t n, void*) { return std::malloc(n); }
void freeFn(void* p, void*) { std::free(p); }
void imguiAllocators(void** a, void** f, void** u) {
    *a = reinterpret_cast<void*>(&allocFn);
    *f = reinterpret_cast<void*>(&freeFn);
    *u = nullptr;
}
uint32_t imguiLayout(uint32_t* out, uint32_t count) {
    uint32_t mine[OTMF_IMGUI_LAYOUT_COUNT];
    otmf_imgui_layout_mine(mine);
    for (uint32_t i = 0; i < count && i < OTMF_IMGUI_LAYOUT_COUNT; i++) out[i] = mine[i];
    return OTMF_IMGUI_LAYOUT_COUNT;
}
const OtmfStyle* style() { return &g_style; }
const OtmfUiMetrics* uiMetrics() { return &g_metrics; }
const OtmfGameInfo* gameInfo() { return &g_game; }
int32_t gameStateNow();
int32_t gameState() { return gameStateNow(); }
int32_t isOnline() { return 0; }
int32_t actionsAllowed(OtmfPluginHandle p) {
    h(p);
    return 1;
}
// ---- race data (off until a test turns it on with g_raceData)
bool g_raceData = false;
int32_t g_state = OTMF_STATE_SOLO_RACE;
const OtmfMapInfo* g_curMap = nullptr;
OtmfCarState g_car = {};
std::vector<int32_t> g_cps;
struct FakeGhost {
    OtmfGhostInfo info;
    std::vector<int32_t> cps;
};
std::vector<FakeGhost> g_ghosts;
int g_carReads = 0, g_ghostReads = 0;
// OpenTMF grants "read-game" only together with OTMF_CAP_GAME_EVENTS in the plugin's info caps (its granted()).
uint32_t g_infoCaps = 0;
int32_t gameStateNow() { return g_state; }
const OtmfMapInfo* currentMap(OtmfPluginHandle p) {
    h(p);
    return g_curMap;
}
OtmfResult carState(OtmfPluginHandle p, int32_t car, OtmfCarState* out) {
    h(p);
    if (!(g_infoCaps & OTMF_CAP_GAME_EVENTS)) return OTMF_ERR_PERMISSION;
    if (!g_raceData) return OTMF_ERR_NOT_SUPPORTED;
    if (!out || out->size < sizeof(uint32_t) * 2 || (car != OTMF_CAR_FOLLOWED && car != 0)) return OTMF_ERR_INVALID_ARG;
    g_carReads++;
    const uint32_t n = out->size < sizeof(g_car) ? out->size : static_cast<uint32_t>(sizeof(g_car)); // size rule 3
    std::memcpy(reinterpret_cast<char*>(out) + sizeof(uint32_t), reinterpret_cast<const char*>(&g_car) + sizeof(uint32_t), n - sizeof(uint32_t));
    out->size = n;
    return OTMF_OK;
}
int32_t cpTimes(OtmfPluginHandle p, int32_t, int32_t* out, int32_t capacity) {
    h(p);
    if (!g_raceData || !(g_infoCaps & OTMF_CAP_GAME_EVENTS)) return 0;
    for (int32_t i = 0; out && i < capacity && i < static_cast<int32_t>(g_cps.size()); i++) out[i] = g_cps[static_cast<size_t>(i)];
    return static_cast<int32_t>(g_cps.size());
}
int32_t players() { return 1; }
int32_t ghostCount(OtmfPluginHandle p) {
    h(p);
    return g_raceData ? static_cast<int32_t>(g_ghosts.size()) : 0;
}
OtmfResult ghost(OtmfPluginHandle p, int32_t i, OtmfGhostInfo* out) {
    h(p);
    if (!g_raceData || i < 0 || i >= static_cast<int32_t>(g_ghosts.size()) || !out) return OTMF_ERR_INVALID_ARG;
    g_ghostReads++;
    const uint32_t n = out->size < sizeof(OtmfGhostInfo) ? out->size : static_cast<uint32_t>(sizeof(OtmfGhostInfo));
    std::memcpy(reinterpret_cast<char*>(out) + sizeof(uint32_t), reinterpret_cast<const char*>(&g_ghosts[static_cast<size_t>(i)].info) + sizeof(uint32_t),
                n - sizeof(uint32_t));
    out->size = n;
    return OTMF_OK;
}
int32_t ghostCps(OtmfPluginHandle p, int32_t i, int32_t* out, int32_t capacity) {
    h(p);
    if (!g_raceData || i < 0 || i >= static_cast<int32_t>(g_ghosts.size())) return 0;
    const std::vector<int32_t>& v = g_ghosts[static_cast<size_t>(i)].cps;
    for (int32_t k = 0; out && k < capacity && k < static_cast<int32_t>(v.size()); k++) out[k] = v[static_cast<size_t>(k)];
    return static_cast<int32_t>(v.size());
}

#ifdef HZOT_FAKE_TMX
// TMX Browser: plugins/tmx-browser/tests/fake_tmx.h answers every exchange request (search, pictures, map files).
#ifndef _MSC_VER
#define __cdecl
#endif
#include "fake_tmx.h"
#endif

// ---- HTTP: canned answers by URL part; async ones are answered at the end of the frame (main thread)
struct Canned {
    std::string urlPart;
    int32_t status;
    std::string body;
    std::string type;
    std::string location;
};
std::vector<Canned> g_canned;
std::vector<std::string> g_httpUrls;
std::vector<uint32_t> g_httpFlags;
struct Pending {
    uint64_t id;
    std::string url;
    uint32_t flags;
    OtmfHttpCallback cb;
    void* user;
    bool cancelled = false;
};
std::mutex g_httpLock;
std::deque<Pending> g_pending;
// The plugin is switched off (LIVE_TOGGLE, toggle()): as in OpenTMF no event, no draw, no hotkey, and what falls due in
// the meantime is dropped for good: queued run_on_game_thread calls and the callbacks of http_request.
bool g_paused = false;
bool g_holdHttp = false;    // no answers for now (a slow or missing network); cancelled requests still end
bool g_lateSync = false;    // http_request_sync gets to the host only after the next http_cancel_all (a worker thread that
                            // was between "take the job" and "ask" at that moment)
uint32_t g_cancelAlls = 0;  // http_cancel_all calls
std::condition_variable g_httpCv;
int g_openSync = 0;
uint64_t g_nextHttpId = 1;
struct OwnedResponse {
    OtmfHttpResponse r;
    std::string body, url;
    std::vector<std::string> hv;
    std::vector<OtmfHttpHeader> headers;
};
std::map<const OtmfHttpResponse*, OwnedResponse*> g_owned; // sync answers until http_free_response
OwnedResponse* answer(uint64_t id, const std::string& url, uint32_t flags) {
    OwnedResponse* o = new OwnedResponse();
    o->r.size = sizeof(o->r);
    o->r.request_id = id;
    o->r.status = OTMF_HTTP_ERR_NOT_ALLOWED;
    o->url = url;
    bool tmx = url.find("https://tmnf.exchange/") == 0 || url.find("https://tmuf.exchange/") == 0 || url.find("https://nations.tm-exchange.com/") == 0 ||
                     url.find("https://sunrise.tm-exchange.com/") == 0 || url.find("https://original.tm-exchange.com/") == 0;
#ifdef HZOT_FAKE_TMX
    if (tmx) {
        struct Put {
            static void __cdecl put(void* ctx, const char* type, const char* location, const void* body, int32_t len) {
                OwnedResponse* r = static_cast<OwnedResponse*>(ctx);
                r->hv = {"content-type", type ? type : ""};
                if (location && *location) {
                    r->hv.push_back("location");
                    r->hv.push_back(location);
                }
                if (body && len > 0) r->body.assign(static_cast<const char*>(body), static_cast<size_t>(len));
            }
        };
        static std::mutex fakeLock; // the plugin's worker threads ask at the same time
        std::lock_guard<std::mutex> lock(fakeLock);
        o->r.status = faketmx::fetch(url.c_str(), (flags & OTMF_HTTP_FOLLOW_REDIRECTS) ? 1 : 0, &Put::put, o);
        if (o->r.status != 200) o->body.clear();
        tmx = false; // answered
    }
#endif
    if (tmx) {
        o->r.status = 404;
        for (const Canned& c : g_canned)
            if (url.find(c.urlPart) != std::string::npos) {
                const bool redirect = c.status >= 300 && c.status < 400;
                o->r.status = c.status;
                o->body = c.body;
                o->hv = {"content-type", c.type};
                if (redirect) {
                    o->hv.push_back("location");
                    o->hv.push_back(c.location);
                    if (flags & OTMF_HTTP_FOLLOW_REDIRECTS) { // follow once
                        for (const Canned& d : g_canned)
                            if (c.location.find(d.urlPart) != std::string::npos) {
                                o->r.status = d.status;
                                o->body = d.body;
                                o->hv = {"content-type", d.type};
                                o->url = c.location;
                                o->r.redirects = 1;
                            }
                    }
                }
                break;
            }
    }
    for (size_t i = 0; i + 1 < o->hv.size(); i += 2) o->headers.push_back(OtmfHttpHeader{o->hv[i].c_str(), o->hv[i + 1].c_str()});
    o->r.final_url = o->url.c_str();
    o->r.headers = o->headers.empty() ? nullptr : o->headers.data();
    o->r.header_count = static_cast<uint32_t>(o->headers.size());
    o->r.body = o->body.data();
    o->r.body_len = static_cast<uint32_t>(o->body.size());
    return o;
}
OtmfResult httpRequest(OtmfPluginHandle p, const OtmfHttpRequest* req, OtmfHttpCallback cb, void* user, uint64_t* outId) {
    h(p);
    if (!req || !req->url || !cb) return OTMF_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lock(g_httpLock);
    const uint64_t id = g_nextHttpId++;
    g_httpUrls.push_back(req->url);
    g_httpFlags.push_back(req->flags);
    g_pending.push_back(Pending{id, req->url, req->flags, cb, user, false});
    if (outId) *outId = id;
    return OTMF_OK;
}
OtmfResult httpRequestSync(OtmfPluginHandle p, const OtmfHttpRequest* req, OtmfHttpResponse** out) {
    h(p);
    if (!req || !req->url || !out) return OTMF_ERR_INVALID_ARG;
    uint64_t id;
    {
        std::lock_guard<std::mutex> lock(g_httpLock);
        id = g_nextHttpId++;
        g_httpUrls.push_back(req->url);
        g_httpFlags.push_back(req->flags);
    }
    bool cancelled = false;
    {
        std::unique_lock<std::mutex> lock(g_httpLock);
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(4); // the test goes on anyway
        const uint32_t before = g_cancelAlls;
        g_openSync++;
        if (g_lateSync) g_httpCv.wait_until(lock, limit, [&] { return g_cancelAlls != before; });
        const uint32_t from = g_cancelAlls;
        g_httpCv.wait_until(lock, limit, [&] { return (!g_holdHttp && !g_lateSync) || g_cancelAlls != from; });
        cancelled = g_cancelAlls != from;
        g_openSync--;
    }
    OwnedResponse* o = answer(id, req->url, req->flags);
    if (cancelled) {
        o->r.status = OTMF_HTTP_ERR_CANCELLED;
        o->r.body = nullptr;
        o->r.body_len = 0;
    }
    std::lock_guard<std::mutex> lock(g_httpLock);
    g_owned[&o->r] = o;
    *out = &o->r;
    return OTMF_OK;
}
void httpFree(OtmfPluginHandle, OtmfHttpResponse* r) {
    std::lock_guard<std::mutex> lock(g_httpLock);
    auto it = g_owned.find(r);
    if (it == g_owned.end()) return;
    delete it->second;
    g_owned.erase(it);
}
// A cancelled request still ends with one callback (OTMF_HTTP_ERR_CANCELLED), unless the plugin is switched off by then.
void httpCancel(OtmfPluginHandle, uint64_t id) {
    std::lock_guard<std::mutex> lock(g_httpLock);
    for (Pending& q : g_pending) q.cancelled |= q.id == id;
}
void httpCancelAll(OtmfPluginHandle) {
    std::lock_guard<std::mutex> lock(g_httpLock);
    for (Pending& q : g_pending) q.cancelled = true;
    g_cancelAlls++;
    g_httpCv.notify_all();
}
// End of a frame: answers to http_request.
void deliverHttp() {
    std::deque<Pending> now;
    {
        std::lock_guard<std::mutex> lock(g_httpLock);
        std::deque<Pending> keep;
        for (const Pending& q : g_pending) (g_holdHttp && !q.cancelled ? keep : now).push_back(q);
        g_pending.swap(keep);
    }
    for (const Pending& q : now) {
        if (g_paused) continue;
        OwnedResponse* o = answer(q.id, q.url, q.flags);
        if (q.cancelled) {
            o->r.status = OTMF_HTTP_ERR_CANCELLED;
            o->r.body = nullptr;
            o->r.body_len = 0;
        }
        q.cb(q.user, &o->r);
        delete o;
    }
}
void subscribe(OtmfPluginHandle p, uint32_t mask) {
    h(p);
    g_subscribed = mask;
}
void subscribeEx(OtmfPluginHandle, uint64_t, uint32_t) {}
void postReplaySaved(OtmfPluginHandle, const char*) {}
std::vector<std::string> g_playPaths;
std::vector<uint32_t> g_playFlags;
// play_map_file as 6.12 has it for the cases the tests reach: a replay in the main menu (watch or OTMF_PLAY_AGAINST),
// OTMF_PLAY_ADD_GHOST in a solo race; elsewhere WRONG_STATE.
OtmfResult playMap(OtmfPluginHandle, const char* path, uint32_t flags) {
    if (!path) return OTMF_ERR_INVALID_ARG;
    g_playPaths.push_back(path);
    g_playFlags.push_back(flags);
    if (flags & OTMF_PLAY_ADD_GHOST) return g_state == OTMF_STATE_SOLO_RACE ? OTMF_OK : OTMF_ERR_WRONG_STATE;
    return g_state == OTMF_STATE_MAIN_MENU ? OTMF_OK : OTMF_ERR_WRONG_STATE;
}
OtmfResult returnToMenu(OtmfPluginHandle) { return OTMF_OK; }
int g_saveCalls = 0;
OtmfResult saveReplay(OtmfPluginHandle, const char*) {
    g_saveCalls++;
    return OTMF_ERR_WRONG_STATE;
}
// Queued like the host does (6.3: the call returns at once, the callback runs on the main thread later): a plugin that
// calls it with its own lock held (tmx-upload's pairing) must not be called back inside it. Run by flushGameThread() at the
// end of every frame, hook call and event.
std::deque<std::pair<OtmfCallback, void*>> g_gameQueue;
std::mutex g_gameQueueLock;
void runOnGameThread(OtmfPluginHandle, OtmfCallback cb, void* user) {
    std::lock_guard<std::mutex> lock(g_gameQueueLock);
    g_gameQueue.emplace_back(cb, user);
}
void flushGameThread() {
    for (;;) {
        std::pair<OtmfCallback, void*> c;
        {
            std::lock_guard<std::mutex> lock(g_gameQueueLock);
            if (g_gameQueue.empty()) return;
            c = g_gameQueue.front();
            g_gameQueue.pop_front();
        }
        if (!g_paused) c.first(c.second);
    }
}
int32_t registerHotkey(OtmfPluginHandle p, const char*, const char*, const char*, OtmfCallback cb, void* user) {
    h(p);
    g_hotkeyCb = cb;
    g_hotkeyUser = user;
    return 7;
}
const char* hotkeyText(OtmfPluginHandle, int32_t) { return "F7"; }
int32_t menuOpen() { return 1; }
void restartNote(OtmfPluginHandle, const char*) {}
int g_textures = 0;
uint64_t createTexture(OtmfPluginHandle p, uint32_t w, uint32_t hh, const void* rgba) {
    h(p);
    if (!g_raceData || !w || !hh || !rgba) return 0;
    g_textures++;
    return 0x1000u + static_cast<uint64_t>(g_textures); // never drawn: the frames are not rendered
}
void releaseTexture(OtmfPluginHandle, uint64_t) {}
OtmfResult registerPanel(OtmfPluginHandle p, const OtmfPanelDef* def) {
    h(p);
    g_panels.push_back(*def);
    g_panelKeys.push_back(def->key ? def->key : "");
    return OTMF_OK;
}
void unregisterPanel(OtmfPluginHandle, const char*) {}
int32_t panelVisible(OtmfPluginHandle, const char*) { return 1; }
void setHostFlag(OtmfPluginHandle, uint32_t, int32_t) {}
uint32_t hostFlags() { return 0; }
OtmfResult openPage(OtmfPluginHandle, const char*) { return OTMF_OK; }
void notify(OtmfPluginHandle p, const OtmfToast* t) {
    h(p);
    g_toasts.push_back(*t);
    g_toastTitles.push_back(t->title ? t->title : "");
}
OtmfResult suspendWidgets(OtmfPluginHandle, const char*, const char*, int32_t) { return OTMF_OK; }
OtmfResult selectPanel(OtmfPluginHandle, const char*) { return OTMF_OK; }
const OtmfVideoFrame* videoFrame() { return nullptr; }
int32_t currentView() { return 0; }
OtmfResult addMenuEntry(OtmfPluginHandle, const OtmfMenuEntry*) { return OTMF_ERR_NOT_SUPPORTED; }
void removeMenuEntry(OtmfPluginHandle, const char*) {}
const char* menuContextPath(OtmfPluginHandle) { return ""; }

OtmfHostApi makeHost() {
    OtmfHostApi a = {};
    a.size = sizeof(a);
    a.abi = OTMF_ABI;
    a.abi_minor = OTMF_ABI_MINOR;
    a.plugin = kHandle;
    a.log = &hostLog;
    a.get_string = &getString;
    a.set_string = &setString;
    a.get_int = &getInt;
    a.set_int = &setInt;
    a.get_float = &getFloat;
    a.set_float = &setFloat;
    a.data_folder = &dataFolder;
    a.imgui_context = &imguiContext;
    a.imgui_version = &imguiVersion;
    a.imgui_allocators = &imguiAllocators;
    a.imgui_layout = &imguiLayout;
    a.style = &style;
    a.ui_metrics = &uiMetrics;
    a.game_info = &gameInfo;
    a.get_game_state = &gameState;
    a.is_online = &isOnline;
    a.actions_allowed = &actionsAllowed;
    a.current_map = &currentMap;
    a.get_car_state = &carState;
    a.get_checkpoint_times = &cpTimes;
    a.local_player_count = &players;
    a.ghost_count = &ghostCount;
    a.get_ghost = &ghost;
    a.get_ghost_checkpoints = &ghostCps;
    a.subscribe = &subscribe;
    a.subscribe_ex = &subscribeEx;
    a.post_replay_saved = &postReplaySaved;
    a.play_map_file = &playMap;
    a.return_to_menu = &returnToMenu;
    a.save_replay = &saveReplay;
    a.run_on_game_thread = &runOnGameThread;
    a.register_hotkey = &registerHotkey;
    a.hotkey_text = &hotkeyText;
    a.menu_open = &menuOpen;
    a.request_restart_note = &restartNote;
    a.create_texture_rgba = &createTexture;
    a.release_texture = &releaseTexture;
    a.register_panel = &registerPanel;
    a.unregister_panel = &unregisterPanel;
    a.panel_visible = &panelVisible;
    a.set_host_flag = &setHostFlag;
    a.host_flags = &hostFlags;
    a.open_page = &openPage;
    a.notify = &notify;
    a.suspend_widgets = &suspendWidgets;
    a.select_panel = &selectPanel;
    a.video_frame = &videoFrame;
    a.current_view = &currentView;
    a.add_menu_entry = &addMenuEntry;
    a.remove_menu_entry = &removeMenuEntry;
    a.menu_context_path = &menuContextPath;
    a.disable_self = &disableSelf;
    a.http_request = &httpRequest;
    a.http_request_sync = &httpRequestSync;
    a.http_free_response = &httpFree;
    a.http_cancel = &httpCancel;
    a.http_cancel_all = &httpCancelAll;
    return a; // shader_* stay NULL: the adapter never calls them
}

void beginFrame() {
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1920, 1080);
    io.DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
}

std::string hook(const char* cmd) {
    flushGameThread();
    char out[1024] = {};
    const int32_t n = hzot_test_hook(cmd, out, sizeof(out));
    flushGameThread();
    return n < 0 ? std::string("-1:") + out : std::string(out);
}
std::string field(const std::string& text, const std::string& key) { // "key=value" in a hook answer
    const size_t at = text.find(key + "=");
    if (at == std::string::npos) return "";
    const size_t b = at + key.size() + 1;
    const size_t e = text.find(' ', b);
    return text.substr(b, e == std::string::npos ? std::string::npos : e - b);
}

// One frame as OpenTMF draws it: the plugin page (draw_menu or its MENU_PAGE panels) in a window, draw_overlay, every
// HUD panel in a window, then the HTTP answers that came in.
void drawFrame(const OtmfPluginCallbacks& cb) {
    beginFrame();
    ImGui::SetNextWindowSize(ImVec2(900, 640));
    ImGui::Begin("plugin page");
    if (cb.draw_menu) cb.draw_menu();
    ImGui::End();
    if (cb.draw_overlay) cb.draw_overlay();
    for (const OtmfPanelDef& p : std::vector<OtmfPanelDef>(g_panels)) {
        ImGui::SetNextWindowSize(ImVec2(520, 360));
        ImGui::Begin(p.key);
        p.draw(p.user);
        ImGui::End();
    }
    ImGui::Render();
    deliverHttp();
    flushGameThread();
}

// A frame while the plugin is switched off: nothing of it is called.
void idleFrame() {
    deliverHttp();
    flushGameThread();
}
// The switch on the Plugins page, in OpenTMF's order: off = the callback while the
// plugin still counts as running, then paused, then every request cancelled; on = running first, then the callback.
void toggle(const OtmfPluginCallbacks& cb, bool on) {
    if (on) {
        g_paused = false;
        if (cb.set_enabled) cb.set_enabled(1);
        return;
    }
    if (cb.set_enabled) cb.set_enabled(0);
    g_paused = true;
    httpCancelAll(kHandle);
}

#ifdef HZOT_FAKE_OUT
namespace fs = std::filesystem;
std::string g_out, g_user;
std::string slash(const fs::path& p) {
    std::string s = p.generic_u8string();
    if (!s.empty() && s.back() != '/') s += '/';
    return s;
}
void writeText(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    FILE* f = std::fopen(p.string().c_str(), "wb");
    if (!f) return;
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
}
#endif

// A replay file as the game writes it (header with UID, time, driver; body with the race time and checkpoint times), as
// plugins/client-common/tests/client_host.cpp makes it.
std::string makeReplay(const std::string& uid, int raceTime, const std::vector<int>& cps, const std::string& driver) {
    auto u32 = [](std::string& o, uint32_t v) { o.append(reinterpret_cast<const char*>(&v), 4); };
    auto str = [&](std::string& o, const std::string& v) {
        u32(o, static_cast<uint32_t>(v.size()));
        o += v;
    };
    std::string hd;
    u32(hd, 2);
    u32(hd, 3);
    u32(hd, 0x40000000);
    str(hd, uid);
    u32(hd, 0x40000000);
    str(hd, "Stadium");
    u32(hd, 0x40000000);
    str(hd, "nadeo");
    u32(hd, static_cast<uint32_t>(raceTime));
    str(hd, driver);
    std::string user;
    u32(user, 1);
    u32(user, 0x03093000);
    u32(user, static_cast<uint32_t>(hd.size()));
    user += hd;
    std::string body;
    u32(body, 0x03092005);
    u32(body, 0x534B4950);
    u32(body, 4);
    u32(body, static_cast<uint32_t>(raceTime));
    u32(body, 0x0309200B);
    u32(body, 0x534B4950);
    u32(body, static_cast<uint32_t>(4 + cps.size() * 8));
    u32(body, static_cast<uint32_t>(cps.size()));
    for (int c : cps) {
        u32(body, static_cast<uint32_t>(c));
        u32(body, 0);
    }
    u32(body, 0xFACADE01);
    std::string f = "GBX";
    f += '\x06';
    f += '\x00';
    f += "BUUR";
    u32(f, 0x03093000);
    u32(f, static_cast<uint32_t>(user.size()));
    f += user;
    u32(f, 3);
    u32(f, 0);
    f += body;
    return f;
}

// The race the plugin tests see: map, a car at 187 km/h steering a bit left with gas, two checkpoints, two ghosts,
// TMX answers. Folders under HZOT_FAKE_OUT (cleared first).
void setupRace(const std::string& id) {
    g_raceData = true;
    g_car.size = sizeof(g_car);
    g_car.flags = OTMF_CAR_VALID | OTMF_CAR_RUNNING;
    g_car.player_index = 0;
    g_car.race_time_ms = 12345;
    g_car.steer = -0.4f;
    g_car.gas = 1.0f;
    g_car.brake = 0.0f;
    g_car.speed_kmh = 187.0f;
    g_car.gear = 4;
    g_car.rpm = 6200.0f;
    g_car.checkpoints_passed = 0;
    g_car.respawns = 1;
    g_car.lap = 1;
    FakeGhost a = {};
    a.info.size = sizeof(a.info);
    a.info.flags = OTMF_GHOST_PERSONAL;
    a.info.finish_ms = 30000;
    a.info.checkpoint_count = 3;
    std::snprintf(a.info.name, sizeof(a.info.name), "%s", "me");
    a.cps = {9000, 19000, 30000};
    FakeGhost b = a;
    b.info.flags = 0;
    b.info.finish_ms = 28500;
    std::snprintf(b.info.name, sizeof(b.info.name), "%s", "Gold");
    b.cps = {8600, 18000, 28500};
    g_ghosts = {a, b};
    if (id == "wr-hunter") { // TMX as tmuf.exchange answers (United: TMUF-X first); longer URL parts first
        g_canned.push_back(Canned{"tmuf.exchange/api/tracks?uid=uid&fields=TrackId,TrackName", 200,
                                  "{\"More\":false,\"Results\":[{\"TrackId\":77,\"TrackName\":\"A01-Race\",\"WRReplay\":{\"ReplayId\":501,"
                                  "\"ReplayTime\":28000,\"User\":{\"Name\":\"WRguy\"}}}]}",
                                  "application/json", ""});
        g_canned.push_back(Canned{"tmuf.exchange/api/tracks?uid=uid&fields=TrackId", 200, "{\"More\":false,\"Results\":[{\"TrackId\":77}]}",
                                  "application/json", ""});
        g_canned.push_back(Canned{"tmuf.exchange/api/replays?trackId=77&count=30&fields=ReplayId,ReplayTime,User.Name,User.UserId", 200,
                                  "{\"More\":false,\"Results\":[{\"ReplayId\":502,\"ReplayTime\":28100,\"User\":{\"Name\":\"WRguy\",\"UserId\":1}},"
                                  "{\"ReplayId\":501,\"ReplayTime\":28000,\"User\":{\"Name\":\"WRguy\",\"UserId\":1}},"
                                  "{\"ReplayId\":503,\"ReplayTime\":28700,\"User\":{\"Name\":\"Second\",\"UserId\":2}}]}",
                                  "application/json", ""});
        g_canned.push_back(Canned{"tmuf.exchange/recordgbx/501", 200, makeReplay("uid", 28000, {8500, 18200, 28000}, "WRguy"), "application/octet-stream", ""});
        g_canned.push_back(Canned{"tmuf.exchange/recordgbx/503", 200, makeReplay("uid", 28700, {8700, 18600, 28700}, "Second"), "application/octet-stream", ""});
    }
#ifdef HZOT_FAKE_OUT
    const fs::path out = fs::u8path(HZOT_FAKE_OUT);
    std::error_code ec;
    fs::remove_all(out, ec);
    fs::create_directories(out / "data" / "plugins" / "data" / id);
    fs::create_directories(out / "scripts");
    fs::create_directories(out / "user" / "Tracks" / "Challenges" / "Downloaded");
    fs::create_directories(out / "user" / "Tracks" / "Replays" / "Downloaded");
    g_out = slash(out);
    g_user = slash(out / "user");
    g_dataFolder = slash(out / "data" / "plugins" / "data" / id);
    static std::string scripts, plugins;
    scripts = slash(out / "scripts");
    plugins = slash(out / "data" / "plugins");
    g_game.scripts_folder = scripts.c_str();
    g_game.plugins_folder = plugins.c_str();
    g_game.user_folder = g_user.c_str();
    g_game.game_folder = g_out.c_str();
    if (id == "scripts") {
        const fs::path ex = fs::u8path(HZOT_FAKE_REPO) / "plugins" / "scripts" / "examples";
        fs::copy(ex, out / "scripts", fs::copy_options::recursive, ec);
        writeText(out / "scripts" / "otmf-check" / "info.toml",
                  "name = \"OpenTMF check\"\ngames = [\"opentmf\"]\nonline = \"online-ok\"\npermissions = [\"ui\", \"read-game\"]\n");
        writeText(out / "scripts" / "otmf-check" / "main.as",
                  "string build = \"other\";\n#if OPENTMF\nstring openTmf() { return \"opentmf\"; }\n#endif\n"
                  "bool said = false, saidCount = false;\n"
                  "void Main() {\n"
                  "#if OPENTMF\n    build = openTmf();\n#endif\n"
                  "    print(\"check name=\" + Game::Name() + \" otmf=\" + Game::IsOpenTMF() + \" forever=\" + Game::IsForever() + \" def=\" + build +\n"
                  "          \" refl=\" + Reflection::Available() + \" err=\" + Reflection::LastError() + \" int=\" + Reflection::GetInt(\"App.X\"));\n"
                  "}\n"
                  "void Render() {\n"
                  "    Game::Race@ r = Game::CurrentRace();\n"
                  "    if (!saidCount && r !is null && r.valid && r.time == 0) {\n        saidCount = true;\n"
                  "        print(\"countdown running=\" + r.running);\n    }\n"
                  "    if (said || r is null || !r.valid || r.checkpoints == 0) return;\n"
                  "    said = true;\n"
                  "    print(\"race time=\" + r.time + \" speed=\" + int(r.speed) + \" gear=\" + r.gear + \" steer=\" + r.steer + \" gas=\" + r.gas +\n"
                  "          \" cps=\" + r.checkpoints + \" cp0=\" + r.CheckpointTime(0) + \" respawns=\" + r.respawns + \" running=\" + r.running);\n"
                  "    UI::Begin(\"Check\");\n"
                  "    UI::Text(\"speed \" + int(r.speed));\n"
                  "    UI::End();\n"
                  "}\n");
    }
#endif
    (void)id;
}

// After the first frame: a race with two checkpoints and a finish, frames in between.
void runRace(const OtmfPluginCallbacks& cb, OtmfMapInfo* map) {
    g_curMap = map;
    OtmfEvent e = {};
    e.size = sizeof(e);
    e.map = map;
    e.play_mode = OTMF_MODE_SOLO;
    e.game_state = OTMF_STATE_SOLO_RACE;
    e.speed_kmh = -1;
    e.is_local_player = 1; // always 1 in ABI 1
    e.type = OTMF_EVENT_MAP_LOADED;
    if (cb.on_event) cb.on_event(&e);
    // the countdown: OTMF_CAR_RUNNING is set already, the race time stays 0; RACE_START comes when it ends
    g_car.race_time_ms = 0;
    g_cps.clear();
    for (int f = 0; f < 3; f++) drawFrame(cb);
    e.type = OTMF_EVENT_RACE_START;
    if (cb.on_event) cb.on_event(&e);
    for (int f = 0; f < 10; f++) {
        g_car.race_time_ms = 1000 + f * 900;
        drawFrame(cb);
    }
    for (int cp = 0; cp < 2; cp++) {
        g_cps.push_back(cp == 0 ? 8800 : 18900);
        g_car.checkpoints_passed = cp + 1;
        e.type = OTMF_EVENT_CHECKPOINT;
        e.checkpoint_index = cp;
        e.time_ms = g_cps.back();
        e.speed_kmh = 201.0f;
        if (cb.on_event) cb.on_event(&e);
        for (int f = 0; f < 5; f++) {
            g_car.race_time_ms = g_cps.back() + 100 * (f + 1);
            drawFrame(cb);
        }
    }
    g_cps.push_back(29500);
    g_car.race_time_ms = 29500;
    g_car.flags = OTMF_CAR_VALID | OTMF_CAR_FINISHED;
    e.type = OTMF_EVENT_FINISH;
    e.time_ms = 29500;
    e.checkpoint_index = 2;
    e.is_pb = 1;
    if (cb.on_event) cb.on_event(&e);
    for (int f = 0; f < 5; f++) drawFrame(cb);
}

} // namespace

int main() {
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    unsigned char* px;
    int w, hh;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&px, &w, &hh);

    g_style.size = sizeof(g_style);
    g_style.theme = OTMF_THEME_STADIUM;
    g_style.scale = 1.25f;
    g_style.card.a = 0.5f;
    g_style.menu_blur = 0xABCDu;
    g_metrics.size = sizeof(g_metrics);
    g_metrics.scale = 1.25f;
    g_game.size = sizeof(g_game);
    g_game.game = OTMF_GAME_OPENTMF;
    g_game.game_name = "OpenTMF";
    g_game.host_version = "0.9.0";
    g_game.platform = "test";
    g_game.language = "en";
    g_game.game_folder = "C:/OpenTMF";
    g_game.user_folder = "C:/Users/me/Documents/TmForever";
    g_game.install_folder = "C:/TmNationsForever";
    g_game.variant = OTMF_VARIANT_UNITED;

    const OtmfPluginInfo* info = otmf_plugin_info();
    check(info && info->abi == OTMF_ABI && info->size == sizeof(OtmfPluginInfo), "otmf_plugin_info");
    if (!info) return 1;
    const std::string id = info->id;
    std::printf("plugin %s (%s), caps 0x%x, flags 0x%x\n", info->id, info->name, info->caps, info->flags);
    g_infoCaps = info->caps;

    const bool race = id != "hzot-test" && id != "sample";
    if (race) setupRace(id);
    OtmfHostApi host = makeHost();
    OtmfPluginCallbacks cb = {};
    cb.size = sizeof(cb);
    check(otmf_plugin_init(&host, &cb) == 0, "otmf_plugin_init returns 0");
    check(cb.size == sizeof(cb) && cb.shutdown, "callbacks filled (size rule 3)");
    check(!g_badHandle, "every call carries the plugin's handle");

    OtmfMapInfo map = {};
    map.size = sizeof(map);
    map.path = "Tracks/A01.Challenge.Gbx";
    map.uid = "uid";
    map.name = "A01-Race";
    map.author = "Nadeo";
    map.environment = "Stadium";
    map.author_time = 23000;
    map.name_formatted = "$fffA01";
    OtmfEvent e = {};
    e.size = sizeof(e);
    e.type = OTMF_EVENT_MAP_LOADED;
    e.map = &map;
    e.player_index = 0;
    e.is_local_player = 1; // always 1 in ABI 1
    if (cb.on_event) cb.on_event(&e);
    e.type = OTMF_EVENT_FINISH;
    e.time_ms = 24567;
    if (cb.on_event) cb.on_event(&e);

    beginFrame();
    if (cb.draw_menu) {
        ImGui::Begin("plugin page");
        cb.draw_menu();
        ImGui::End();
    }
    if (cb.draw_overlay) cb.draw_overlay();
    for (const OtmfPanelDef& p : g_panels) {
        ImGui::Begin(p.key);
        p.draw(p.user);
        ImGui::End();
    }
    ImGui::Render();

    if (race) {
        runRace(cb, &map);
        check(!has(g_log, "stopped:"), "no failure in " + std::to_string(g_log.size()) + " log lines");
        check(g_disableCalls == 0, "disable_self never called");
        check(!g_badHandle, "every call carries the plugin's handle (after the race)");
    }
    if (id == "scripts") {
        check(has(g_log, "AngelScript 2.38.0"), "scripts: engine up");
        check(has(g_log, "check name=opentmf otmf=true forever=false def=opentmf refl=false err=not available in OpenTMF int=0"),
              "scripts: Game::Name, IsOpenTMF, #if OPENTMF, Reflection answers 'not available'");
        check(has(g_log, "race time=") && has(g_log, "speed=187 gear=4 steer=-0.4 gas=1") && has(g_log, "respawns=1 running=true"),
              "scripts: Game::CurrentRace from get_car_state");
        check(has(g_log, "cp0=8800"), "scripts: checkpoint times from get_checkpoint_times");
        check(has(g_log, "countdown running=false"), "scripts: CurrentRace().running is false in the countdown, as on Horizon");
        check(g_carReads > 0, "scripts: car read through the ABI");
        check(g_panelKeys.size() >= 2 && g_panelKeys[0] == "scripts" && g_panelKeys[1] == "options", "scripts: its two menu panels");
        check(!has(g_log, "Other game"), "scripts: the examples run on OpenTMF");
    } else if (id == "input-display") {
        const std::string st = hook("state");
        std::printf("  input-display state: %s\n", st.c_str());
        check(field(st, "car") == "1" && field(st, "steer") == "-0.40" && field(st, "gas") == "1.00" && field(st, "brake") == "0.00",
              "input-display: steer/gas/brake from get_car_state");
        check(field(st, "speed") == "187" && field(st, "gear") == "4" && field(st, "rpm") == "6200", "input-display: speed, gear, rpm");
        check(g_carReads >= 20, "input-display: the car read every frame");
        check(g_panelKeys.size() == 1 && g_panelKeys[0] == "inputs" && (g_panels[0].flags & OTMF_PANEL_HUD) && (g_panels[0].flags & OTMF_PANEL_NO_BACKGROUND),
              "input-display: its HUD widget");
        for (int style = 0; style < 5; style++) { // every look draws
            hook(("style " + std::to_string(style)).c_str());
            drawFrame(cb);
        }
        check(!has(g_log, "stopped:"), "input-display: all five styles draw");
        g_car.flags = OTMF_CAR_VALID | OTMF_CAR_REPLAY;
        g_car.race_time_ms = 4321;
        g_car.steer = 0.75f;
        drawFrame(cb);
        const std::string rp = hook("state");
        check(field(rp, "replay") == "1" && field(rp, "rt") == "4321" && field(rp, "steer") == "0.75", "input-display: a replay's inputs (OTMF_CAR_REPLAY)");
    } else if (id == "wr-hunter") {
        check((info->caps & (OTMF_CAP_NETWORK | OTMF_CAP_GAME_CONTROL | OTMF_CAP_GAME_EVENTS)) == (OTMF_CAP_NETWORK | OTMF_CAP_GAME_CONTROL | OTMF_CAP_GAME_EVENTS),
              "wr-hunter: caps network, game control, events");
        const std::string st = hook("state");
        std::printf("  wr-hunter state: %s\n", st.c_str());
        check(field(st, "map") == "uid" && field(st, "uid") == "1", "wr-hunter: map by UID (the event's map)");
        check(field(st, "splits") == "8800,18900,29500" && field(st, "run") == "2", "wr-hunter: splits from get_checkpoint_times, the finish last");
        check(field(st, "finishes") == "2" && field(st, "pb") == "24567", "wr-hunter: finishes and PB kept");
        bool recordAsked = false, replayAsked = false;
        for (const std::string& u : g_httpUrls) {
            recordAsked |= u == "https://tmuf.exchange/api/tracks?uid=uid&fields=TrackId,TrackName,WRReplay.ReplayId,WRReplay.ReplayTime,WRReplay.User.Name";
            replayAsked |= u == "https://tmuf.exchange/recordgbx/501";
            check(u.find("https://tmuf.exchange/") == 0 || u.find("https://tmnf.exchange/") == 0, "wr-hunter: only TMX hosts (" + u + ")");
        }
        check(recordAsked && replayAsked, "wr-hunter: TMX record and its replay through http_request (no bridge)");
        check(field(st, "target") == "28000" && field(st, "targetSplits") == "3", "wr-hunter: the TMX record replay is the split target");
        // the TMX top panel asked when it was first drawn: one row per driver, the fastest first
        const std::string top = hook("top");
        std::printf("  wr-hunter top: %s\n", top.c_str());
        check(field(top, "state") == "2" && field(top, "n") == "2" && field(top, "rank") == "#1", "wr-hunter: TMX top (api/replays, one per driver)");
        int trackAsks = 0;
        for (const std::string& u : g_httpUrls)
            if (u == "https://tmuf.exchange/api/tracks?uid=uid&fields=TrackId") ++trackAsks;
        check(trackAsks == 0, "wr-hunter: the top list reuses the record's TrackId, no own tracks?uid request (" + std::to_string(trackAsks) + ")");
        // the race's fastest ghost as the target (times from get_ghost / get_ghost_checkpoints)
        hook("target 2");
        for (int f = 0; f < 62; f++) drawFrame(cb);
        const std::string gs = hook("state");
        check(field(gs, "target") == "28500" && field(gs, "targetSplits") == "3" && g_ghostReads > 0, "wr-hunter: race ghost from get_ghost");
        hook("target 1");
        // in a replay: the followed car's run at the replay's time
        g_state = OTMF_STATE_REPLAY;
        g_car.flags = OTMF_CAR_VALID | OTMF_CAR_REPLAY | OTMF_CAR_RUNNING;
        g_car.race_time_ms = 12000;
        g_cps = {8800};
        for (int f = 0; f < 3; f++) drawFrame(cb);
        check(has(g_log, "replay: the run widgets follow the replay"), "wr-hunter: replays followed (OTMF_CAR_REPLAY)");
#ifdef HZOT_FAKE_OUT // the plugin builds only (user folder on disk)
        // Race the record from the main menu: the cached record replay, copied to Replays/Downloaded, OTMF_PLAY_AGAINST
        g_state = OTMF_STATE_MAIN_MENU;
        g_car.flags = 0;
        drawFrame(cb);
        const std::string rr = hook("race");
        std::printf("  wr-hunter race: %s\n", rr.c_str());
        std::string played = g_playPaths.empty() ? std::string() : g_playPaths[0];
#ifdef _WIN32
        for (char& c : played) // Windows: the plugin's own backslashes are fine there
            if (c == '\\') c = '/';
#endif
        check(g_playPaths.size() == 1 && g_playFlags[0] == OTMF_PLAY_AGAINST && played.find(g_user) == 0 &&
                  played.find("Tracks/Replays/Downloaded/") != std::string::npos && played.find('\\') == std::string::npos &&
                  fs::exists(fs::u8path(played)),
              "wr-hunter: Race the record: replay copied to Replays/Downloaded, handed over with OTMF_PLAY_AGAINST");
        check(rr == "Starting the race against the replay.", "wr-hunter: race status");
#endif
        for (int f = 0; f < 3; f++) drawFrame(cb);
        check(!has(g_log, "stopped:"), "wr-hunter: no failure");

        // a restart before the first checkpoint is a reset, although the race time is 0 again in the countdown
        g_state = OTMF_STATE_SOLO_RACE;
        e.map = &map;
        e.type = OTMF_EVENT_RACE_START;
        g_cps.clear();
        g_car.flags = OTMF_CAR_VALID | OTMF_CAR_RUNNING;
        g_car.race_time_ms = 0;
        cb.on_event(&e);
        const int resets0 = atoi(field(hook("state"), "resets").c_str());
        for (int f = 0; f < 4; f++) {
            g_car.race_time_ms = 1000 * (f + 1);
            drawFrame(cb);
        }
        g_car.race_time_ms = 0;
        for (int f = 0; f < 4; f++) drawFrame(cb);
        cb.on_event(&e);
        check(atoi(field(hook("state"), "resets").c_str()) == resets0 + 1, "wr-hunter: a restart before the first checkpoint counts as a reset");

        // switched off while TMX is still being asked, on again: it asks again instead of waiting forever
        check(cb.set_enabled != nullptr, "wr-hunter: set_enabled");
        OtmfMapInfo map2 = map;
        map2.uid = "uid2";
        map2.name = "B01-Race";
        g_canned.push_back(Canned{"tmuf.exchange/api/tracks?uid=uid2&fields=TrackId", 200,
                                  "{\"More\":false,\"Results\":[{\"TrackId\":78,\"TrackName\":\"B01-Race\",\"WRReplay\":{\"ReplayId\":601,"
                                  "\"ReplayTime\":31000,\"User\":{\"Name\":\"WRguy\"}}}]}",
                                  "application/json", ""});
        g_canned.push_back(Canned{"tmuf.exchange/api/replays?trackId=78", 200,
                                  "{\"More\":false,\"Results\":[{\"ReplayId\":601,\"ReplayTime\":31000,\"User\":{\"Name\":\"WRguy\",\"UserId\":1}},"
                                  "{\"ReplayId\":602,\"ReplayTime\":31500,\"User\":{\"Name\":\"Second\",\"UserId\":2}}]}",
                                  "application/json", ""});
        g_canned.push_back(Canned{"tmuf.exchange/recordgbx/601", 200, makeReplay("uid2", 31000, {15000, 31000}, "WRguy"), "application/octet-stream", ""});
        g_canned.push_back(Canned{"tmuf.exchange/recordgbx/602", 200, makeReplay("uid2", 31500, {15500, 31500}, "Second"), "application/octet-stream", ""});
        g_holdHttp = true;
        g_curMap = &map2;
        e.map = &map2;
        e.type = OTMF_EVENT_MAP_LOADED;
        cb.on_event(&e);
        for (int f = 0; f < 3; f++) drawFrame(cb);
        check(field(hook("top"), "state") == "1", "wr-hunter: the top list waits for TMX");
        toggle(cb, false);
        for (int f = 0; f < 3; f++) idleFrame();
        toggle(cb, true);
        g_holdHttp = false;
        for (int f = 0; f < 6; f++) drawFrame(cb);
        check(field(hook("top"), "state") == "2" && field(hook("top"), "n") == "2", "wr-hunter: off and on while TMX was asked: the top list comes (" + hook("top") + ")");
        check(field(hook("state"), "target") == "31000", "wr-hunter: ... and the record is the split target");

        // the same during the download of a replay from the top list
        g_holdHttp = true;
        g_playPaths.clear();
        g_playFlags.clear();
        hook("racetop 2");
        check(field(hook("top"), "dl") == "1", "wr-hunter: a replay of the top list downloads");
        toggle(cb, false);
        idleFrame();
        toggle(cb, true);
        check(field(hook("top"), "dl") == "0", "wr-hunter: off and on during a download: the buttons work again");
        g_holdHttp = false;
        hook("racetop 2");
        for (int f = 0; f < 3; f++) drawFrame(cb);
        check(g_playPaths.size() == 1 && g_playFlags[0] == OTMF_PLAY_ADD_GHOST, "wr-hunter: ... and the ghost joins the race");

        // another map while it is switched off: the stats and the target follow the map there is now
        toggle(cb, false);
        g_curMap = &map;
        idleFrame();
        toggle(cb, true);
        for (int f = 0; f < 3; f++) drawFrame(cb);
        check(field(hook("state"), "map") == "uid" && field(hook("state"), "target") == "28000", "wr-hunter: the map changed while it was off (" + field(hook("state"), "map") + ")");

        // Replay file: my replays are in the user folder
        const std::string rf = hook("replays");
        std::string rfs = rf;
        for (char& c : rfs)
            if (c == '\\') c = '/';
#ifdef HZOT_FAKE_OUT
        check(rfs == g_user + "Tracks/Replays/", "wr-hunter: Replay file looks in the user folder (" + rf + ")");

        // a phone without a copied TrackMania folder: user_folder is empty, the replay is raced from the data folder
        g_state = OTMF_STATE_MAIN_MENU;
        g_car.flags = 0;
        g_game.user_folder = "";
        g_playPaths.clear();
        g_playFlags.clear();
        drawFrame(cb);
        hook("racetop 2");
        for (int f = 0; f < 3; f++) drawFrame(cb);
        std::string own = g_playPaths.empty() ? std::string() : g_playPaths[0];
        for (char& c : own)
            if (c == '\\') c = '/';
        check(g_playPaths.size() == 1 && g_playFlags[0] == OTMF_PLAY_AGAINST && own.find(g_dataFolder) == 0, "wr-hunter: no user folder: raced from the data folder (" + own + ")");
        g_playPaths.clear();
        hook("race");
        check(g_playPaths.size() == 1, "wr-hunter: no user folder: Race the record too");
        g_game.user_folder = g_user.c_str();
#endif
        check(!has(g_log, "stopped:"), "wr-hunter: no failure after all that");
    } else if (id == "tmx-browser") {
#ifdef HZOT_FAKE_TMX
        check((info->caps & OTMF_CAP_NETWORK) != 0, "tmx-browser: caps network");
        // a search on the game's exchange (United: TMUF-X), answered on the plugin's worker thread through http_request_sync
        auto waitFor = [&](const char* what, const std::function<bool(const std::string&)>& done) {
            std::string st;
            for (int i = 0; i < 600; i++) { // the plugin keeps 1 s between API requests, 250 ms between pictures
                drawFrame(cb);
                st = hook("state");
                if (done(st)) return st;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            std::printf("  tmx-browser: no %s: %s\n", what, st.c_str());
            return st;
        };
        hook("search");
        std::string st = waitFor("results", [](const std::string& t) { return field(t, "results") != "0" && field(t, "loading") == "0"; });
        std::printf("  tmx-browser search: %.160s\n", st.c_str());
        check(field(st, "game") == "tmuf" && field(st, "results") == "12" && field(st, "more") == "1", "tmx-browser: search (TMUF-X, 12 maps, more)");
        st = waitFor("pictures", [](const std::string& t) { return atoi(field(t, "created").c_str()) >= 2 && field(t, "inflight") == "0"; });
        check(atoi(field(st, "created").c_str()) >= 2 && g_textures == atoi(field(st, "created").c_str()), "tmx-browser: pictures of the visible cards as host textures (create_texture_rgba)");
        bool mediaLane = false, apiLane = true;
        {
            std::lock_guard<std::mutex> lock(g_httpLock);
            for (size_t i = 0; i < g_httpUrls.size(); i++) {
                if (g_httpUrls[i].find("/trackshow/") != std::string::npos) mediaLane |= (g_httpFlags[i] & OTMF_HTTP_LANE_MEDIA) != 0;
                if (g_httpUrls[i].find("/api/") != std::string::npos) apiLane &= (g_httpFlags[i] & OTMF_HTTP_LANE_MEDIA) == 0;
            }
        }
        check(mediaLane && apiLane, "tmx-browser: pictures on the media lane, API requests not");
        // Play from the main menu: the map file into the user folder, then play_map_file
        g_state = OTMF_STATE_MAIN_MENU;
        hook("select 2");
        hook("play");
        st = waitFor("start", [](const std::string&) { return !g_playPaths.empty(); });
        std::string played = g_playPaths.empty() ? std::string() : g_playPaths[0];
#ifdef _WIN32
        for (char& c : played)
            if (c == '\\') c = '/';
#endif
        std::printf("  tmx-browser play: %s\n", played.c_str());
        check(g_playPaths.size() == 1 && g_playFlags[0] == 0 && played.find(g_user + "Tracks/Challenges/Downloaded/_Horizon/") == 0 &&
                  played.find(".Challenge.Gbx") != std::string::npos && played.find('\\') == std::string::npos && fs::exists(fs::u8path(played)),
              "tmx-browser: map saved in the user folder and started with play_map_file");
        check(faketmx::count("/trackgbx/") == 1 && faketmx::count("/trackplay/") == 0, "tmx-browser: map file from /trackgbx/, no tmtp link");
        st = hook("state");
        check(field(st, "msg").find("Map started") != std::string::npos || has(g_log, "play_map_file -> 0"), "tmx-browser: started");
        check(!has(g_log, "stopped:"), "tmx-browser: no failure");

        // a phone without a copied TrackMania folder: user_folder is empty, the map is kept in the data folder
        g_game.user_folder = "";
        g_playPaths.clear();
        g_playFlags.clear();
        hook("select 3");
        hook("play");
        st = waitFor("start without a user folder", [](const std::string& t) { return !g_playPaths.empty() || field(t, "busy") == "0"; });
        for (int f = 0; f < 5; f++) drawFrame(cb);
        std::string own = g_playPaths.empty() ? std::string() : g_playPaths[0];
        for (char& c : own)
            if (c == '\\') c = '/';
        check(own.find(g_dataFolder) == 0 && fs::exists(fs::u8path(own)), "tmx-browser: no user folder: the map is kept in the data folder and started (" + own + ")");
        g_game.user_folder = g_user.c_str();

        // switched off during a search and on again: nothing hangs, the next search works
        g_holdHttp = true;
        hook("search");
        toggle(cb, false);
        for (int f = 0; f < 3; f++) idleFrame();
        toggle(cb, true);
        g_holdHttp = false;
        check(field(hook("state"), "loading") == "0", "tmx-browser: off and on during a search: not loading any more");
        hook("search");
        st = waitFor("results after off and on", [](const std::string& t) { return field(t, "results") != "0" && field(t, "loading") == "0"; });
        check(field(st, "results") == "12", "tmx-browser: ... and searching works again");

        // the game quits while a worker thread is about to ask: its request reaches the host after http_cancel_all
        g_lateSync = true;
        hook("search");
        for (int i = 0; i < 300; i++) {
            {
                std::lock_guard<std::mutex> lock(g_httpLock);
                if (g_openSync > 0) break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        check(g_openSync > 0, "tmx-browser: a request on its way to the host");
        const auto quit0 = std::chrono::steady_clock::now();
        cb.shutdown();
        cb.shutdown = nullptr;
        const long long quitMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - quit0).count();
        check(quitMs < 1000, "tmx-browser: shutdown does not wait for that request (" + std::to_string(quitMs) + " ms)");
        g_lateSync = false;
#else
        check(false, "tmx-browser: built without HZOT_FAKE_TMX");
#endif
    } else if (id == "tmx-upload") {
#ifdef HZOT_FAKE_OUT
        // OpenTMF has no rule for a plugin that listens on 127.0.0.1 (PLUGIN-API 4.4: "nicht in v1"): the plugin starts no
        // server and says so; the queue, the rules and the request handler (what a server would pass on) still run.
        check((info->caps & (OTMF_CAP_MENU | OTMF_CAP_OVERLAY | OTMF_CAP_GAME_EVENTS | OTMF_CAP_GAME_CONTROL)) ==
                      (OTMF_CAP_MENU | OTMF_CAP_OVERLAY | OTMF_CAP_GAME_EVENTS | OTMF_CAP_GAME_CONTROL) && !(info->caps & OTMF_CAP_NETWORK),
              "tmx-upload: caps menu, overlay, events, game control (save_replay), no network");
        check((g_subscribed & (1u << OTMF_EVENT_REPLAY_SAVED)) != 0 && (g_subscribed & (1u << OTMF_EVENT_FINISH)) != 0,
              "tmx-upload: subscribed to FINISH and REPLAY_SAVED");
        drawFrame(cb);
        check(hook("op 2") == "noserver:0:0", "tmx-upload: no server started (mode noserver)");
        check(hook("op 11") == "Uploader: not available in OpenTMF yet", "tmx-upload: the page's status line says there is no server");
        check(has(g_log, "bridge: not started, OpenTMF has no local server for plugins"), "tmx-upload: logged");
        check(g_httpUrls.empty() && g_playPaths.empty(), "tmx-upload: no HTTP request, no play_map_file");
        check(hook("op 7 1").rfind("-1:", 0) == 0 && hook("op 10 1").rfind("-1:", 0) == 0, "tmx-upload: no socket or handover ops in this build");

        // a replay the game wrote after the local finish (runRace ended with FINISH)
        const fs::path replays = fs::u8path(g_user) / "Tracks" / "Replays";
        const std::string full = slash(replays) + "A01-Race_me.Replay.Gbx";
        const std::string tmxCopy = slash(replays) + "A01-Race_me TMX.Replay.Gbx";
        const std::string watched = slash(replays) + "Watched.Replay.Gbx";
        for (const std::string* f : {&full, &tmxCopy, &watched}) writeText(fs::u8path(*f), makeReplay("uid", 29500, {8800, 18900, 29500}, "me"));
        OtmfEvent re = {};
        re.size = sizeof(re);
        re.type = OTMF_EVENT_REPLAY_SAVED;
        re.map = &map;
        re.is_local_player = 1;
        re.game_state = OTMF_STATE_END_RACE;
        re.play_mode = OTMF_MODE_REPLAY; // watching a replay: never queued
        re.path = watched.c_str();
        re.source = "opentmf";
        cb.on_event(&re);
        check(hook("op 4") == "idle:0:0:0", "tmx-upload: a replay saved while watching a replay is not queued");
        re.play_mode = OTMF_MODE_SOLO;
        re.path = full.c_str();
        cb.on_event(&re);
        drawFrame(cb);
        check(hook("op 4") == "idle:0:0:1" && has(g_log, "queued A01-Race_me.Replay.Gbx (map uid confirmed)"),
              "tmx-upload: the saved replay is queued, map UID found in its header");
        re.path = tmxCopy.c_str();
        cb.on_event(&re);
        drawFrame(cb);
        check(hook("op 4") == "idle:0:0:1" && has(g_log, "queued A01-Race_me TMX.Replay.Gbx"), "tmx-upload: the TMX copy of a finish replaces the full file");
        re.path = "C:/nowhere/not-there.Replay.Gbx";
        cb.on_event(&re);
        const std::string wrongEnd = slash(replays) + "x.txt";
        writeText(fs::u8path(wrongEnd), "x");
        re.path = wrongEnd.c_str();
        cb.on_event(&re);
        check(hook("op 4") == "idle:0:0:1", "tmx-upload: a missing file or a wrong ending is not queued");

        // the bridge's protocol through the handler
        auto req = [&](const std::string& c) { return hook(("req " + c).c_str()); };
        auto between = [](const std::string& text, const std::string& a, const std::string& b) {
            const size_t i = text.find(a);
            if (i == std::string::npos) return std::string();
            const size_t j = text.find(b, i + a.size());
            return text.substr(i + a.size(), j == std::string::npos ? std::string::npos : j - i - a.size());
        };
        std::string r = req("GET /v1/ping - -");
        check(r.rfind("200 ", 0) == 0 && r.find("\"mod\":\"horizon-tmx-upload 0.1.3\"") != std::string::npos, "tmx-upload: /v1/ping");
        check(req("GET /v1/next?wait=0 - -").rfind("401 ", 0) == 0, "tmx-upload: an unpaired app gets 401");
        check(req("POST /v1/pair - -").find("\"status\":\"pending\"") != std::string::npos && hook("op 4").rfind("asked:", 0) == 0,
              "tmx-upload: /v1/pair asks (pending)");
        drawFrame(cb);
        check(!has(g_log, "stopped:"), "tmx-upload: the page and the overlay draw the pairing question");
        hook("op 1 1"); // Allow
        r = req("POST /v1/pair - -");
        const std::string key = between(r, "\"key\":\"", "\"");
        check(r.rfind("200 ", 0) == 0 && key.size() == 32 && g_settings["Tokens"] == key, "tmx-upload: after Allow /v1/pair hands out a key, kept in the settings");
        r = req("GET /v1/hello " + key + " -");
        check(r.find("\"game\":\"tmuf\"") != std::string::npos && r.find("\"linked\":true") != std::string::npos, "tmx-upload: /v1/hello (United: site code tmuf)");
        r = req("GET /v1/next?wait=0 " + key + " -");
        const std::string id1 = between(r, "\"id\":\"", "\"");
        check(!id1.empty() && r.find("\"fileName\":\"A01-Race_me TMX.Replay.Gbx\"") != std::string::npos && r.find("\"timeMs\":29500") != std::string::npos &&
                  r.find("\"verified\":true") != std::string::npos && r.find("\"site\":\"tmuf\"") != std::string::npos,
              "tmx-upload: /v1/next offers the TMX copy (time, verified, site)");
        check(req("GET /v1/file?id=" + id1 + " " + key + " -").rfind("200 ", 0) == 0 && req("GET /v1/file?id=nope " + key + " -").rfind("404 ", 0) == 0,
              "tmx-upload: /v1/file gives the file, 404 for an unknown id");
        r = req("POST /v1/result " + key + " {\"id\":\"" + id1 + "\",\"ok\":true,\"detail\":\"Uploaded\",\"link\":\"https://tmuf.exchange/replayshow/1\"}");
        check(r.rfind("200 ", 0) == 0 && hook("op 4") == "idle:1:1:0", "tmx-upload: /v1/result removes the job, one result");
        check(req("POST /v1/result " + key + " {\"id\":\"" + id1 + "\",\"ok\":true}").rfind("404 ", 0) == 0, "tmx-upload: a second result for the same id is 404");
        check(req("GET /v1/next?wait=0 " + key + " -").find("\"upload\":null") != std::string::npos, "tmx-upload: queue empty after the result");
        drawFrame(cb);
        check(!has(g_log, "stopped:"), "tmx-upload: the page draws the results");

        // Upload last: the finish is in the queue already, so it is offered again under a new id
        hook("op 6");
        r = req("GET /v1/next?wait=0 " + key + " -");
        check(hook("op 4") == "idle:1:1:1" && between(r, "\"id\":\"", "\"") != id1 && g_saveCalls == 0, "tmx-upload: Upload last offers the newest replay again (no save_replay needed)");
        // a new finish with no file yet: it asks the host to save the replay; the host says WRONG_STATE, so the queued one is offered
        OtmfEvent fin = re;
        fin.type = OTMF_EVENT_FINISH;
        fin.time_ms = 28000;
        fin.play_mode = OTMF_MODE_SOLO;
        fin.path = nullptr;
        cb.on_event(&fin);
        hook("op 6");
        drawFrame(cb); // the plugin's log lines go out on the next frame
        check(g_saveCalls == 1 && has(g_log, "save_replay returned"), "tmx-upload: Upload last after a finish without a file calls save_replay, falls back when the host refuses");
        check(!has(g_log, "stopped:") && g_disableCalls == 0, "tmx-upload: no failure");
#else
        check(false, "tmx-upload: built without HZOT_FAKE_OUT");
#endif
    } else if (id == "hzot-test") {
        check((info->caps & (OTMF_CAP_MENU | OTMF_CAP_GAME_EVENTS | OTMF_CAP_OVERLAY | OTMF_CAP_NETWORK)) ==
                  (OTMF_CAP_MENU | OTMF_CAP_GAME_EVENTS | OTMF_CAP_OVERLAY | OTMF_CAP_NETWORK),
              "caps: menu, events, overlay (panels), extra network");
        check(cb.draw_menu && cb.on_event && !cb.draw_overlay && cb.set_enabled, "the callbacks it has, and the adapter's own set_enabled");
        check(has(g_log, "init: imgui 1, minor 13"), "Horizon ABI 1.13 table, ImGui attached through the adapter");
#ifdef _WIN32
        check(has(g_log, "folder C:\\OpenTMF\\data\\plugins\\data\\test\\"), "data folder with backslashes on Windows");
#else
        check(has(g_log, "folder C:/OpenTMF/data/plugins/data/test/"), "data folder as OpenTMF gives it");
#endif
        check(has(g_log, "get_string 7 'fallbac'"), "get_string: Horizon's length (what was written)");
        check(has(g_log, "game 0x20 OpenTMF variant 2 engine none device none"), "game info: OpenTMF (0x20), United, no engine, no device");
        check(has(g_log, "bridge 0"), "bridge off");
        check(has(g_log, "style theme 0 scale 1.25 card.a 0.50"), "style converted (to card)");
        check(g_subscribed == ((1u << 1) | (1u << 5)), "subscribe mask passed");
        check(g_panels.size() == 1 && g_panels[0].flags == (OTMF_PANEL_HUD | OTMF_PANEL_ON_MAP) && g_panels[0].default_bg == 40 &&
                  g_panels[0].size == sizeof(OtmfPanelDef),
              "panel converted");
        check(g_toastTitles.size() == 1 && g_toastTitles[0] == "Loaded" && g_toasts[0].kind == OTMF_TOAST_OK, "toast converted");
        check(std::string(hzot_test_last()) == "finish 24567", "events converted (map name, time, no engine object)");
        if (g_hotkeyCb) g_hotkeyCb(g_hotkeyUser);
        check(std::string(hzot_test_last()) == "hotkey", "hotkey through the guard");
        // switched off with a call still queued: Horizon runs it all the same, OpenTMF drops what it was handed
        hzot_test_hook("queue", nullptr, 0);
        toggle(cb, false);
        idleFrame();
        check(std::string(hzot_test_last()) == "queued", "a queued call is not lost when the plugin is switched off");
        hzot_test_hook("clear", nullptr, 0);
        hzot_test_hook("queue", nullptr, 0); // a worker thread's, while it is off
        idleFrame();
        toggle(cb, true);
        check(std::string(hzot_test_last()) == "queued", "a call queued while it is off runs when it is on again");
        // the map changed while it was off: MAP_LOADED comes after switching on; the same map: no event
        hzot_test_hook("clear", nullptr, 0);
        toggle(cb, false);
        OtmfMapInfo other = map;
        other.uid = "uid2";
        other.name = "B01-Race";
        g_curMap = &other;
        toggle(cb, true);
        check(std::string(hzot_test_last()) == "map B01-Race", "MAP_LOADED for a map loaded while it was off");
        hzot_test_hook("clear", nullptr, 0);
        toggle(cb, false);
        toggle(cb, true);
        check(std::string(hzot_test_last()) == "none", "no MAP_LOADED again for the same map");
        g_curMap = &map;
        // the checks below expect it
        hzot_test_hook("hotkey", nullptr, 0);
        // a panel that throws: caught, logged, toast, no more calls
        g_settings["throw_in_panel"] = "1";
        beginFrame();
        ImGui::Begin("run");
        g_panels[0].draw(g_panels[0].user);
        ImGui::End();
        ImGui::Render();
        check(has(g_log, "stopped: a panel failed (panel test throw)"), "exception caught and logged");
        check(g_toasts.size() == 2 && g_toasts[1].kind == OTMF_TOAST_ERROR, "error toast");
        check(g_disableCalls == 1 && g_disableReason.find("panel test throw") != std::string::npos,
              "disable_self called once with the reason");
        e.type = OTMF_EVENT_MAP_LOADED;
        cb.on_event(&e);
        check(std::string(hzot_test_last()) == "hotkey", "no more calls after the failure");
        if (g_hotkeyCb) g_hotkeyCb(g_hotkeyUser);
        check(g_disableCalls == 1, "disable_self stays at one call after later calls");
    } else if (id == "sample") {
        check(cb.draw_menu && cb.draw_overlay && cb.on_event && cb.set_enabled, "sample: all callbacks");
        check(has(g_log, "loaded in OpenTMF"), "sample: Init ran, game_info works");
        check(g_panelKeys.size() == 2 && g_panelKeys[0] == "events" && g_panelKeys[1] == "clock", "sample: its two panels");
        check(!has(g_log, "stopped:"), "sample: no failure");
    }
    if (id != "hzot-test") check(!g_settingsOffMain, "settings only on the main thread");
    flushGameThread();
    if (cb.shutdown) cb.shutdown();
    ImGui::DestroyContext();
    std::printf("%s: %d passed, %d failed\n", id.c_str(), g_pass, g_fail);
    return g_fail ? 1 : 0;
}

// horizon_on_opentmf.h - a Horizon plugin (horizon_plugin.h, ABI 1.13) as an OpenTMF plugin (opentmf_plugin.h, ABI 1).
// C++17, header only, MIT licence. Written against opentmf_plugin.h ABI 1.1 (OpenTMF commit c230475).
//
// The plugin's code stays as it is. One file of the plugin (or a new one) adds:
//
//     #define HZOT_DRAW_MENU      // the plugin defines HorizonPlugin_DrawMenu    (only those it has)
//     #define HZOT_DRAW_OVERLAY   //                    HorizonPlugin_DrawOverlay
//     #define HZOT_ON_EVENT       //                    HorizonPlugin_OnEvent
//     #define HZOT_SET_ENABLED    //                    HorizonPlugin_SetEnabled
//     #define HZOT_ON_FRAME       // optional: void hzot_on_frame(const OtmfFrameInfo*) (frame timing, OpenTMF only)
//     #define HZOT_EXTRA_CAPS OTMF_CAP_NETWORK   // optional: OpenTMF capabilities Horizon has no bit for
//     #define HORIZON_ON_OPENTMF_IMPLEMENTATION
//     #include "imgui.h"                // before it, if the plugin draws (enables the ImGui layout check)
//     #include "horizon_on_opentmf.h"
//
// and the build gets -DHORIZON_EXPORT= (the HorizonPlugin_* functions stay internal; the library exports only
// otmf_plugin_info and otmf_plugin_init) and -DOTMF_PLUGIN_BUILD. The two headers must be on the include path.
//
// What it does: otmf_plugin_init builds a HorizonHostApi whose entries call OpenTMF's table, then calls
// HorizonPlugin_Init with it. Events, panels, toasts, styles, metrics and video frames are converted; every call into
// the plugin (callbacks, panel draws, hotkeys, queued calls) is guarded: a C++ exception never reaches OpenTMF. After
// one, the plugin gets no more calls, and the player sees a toast. What does not map (engine pointers, reflection, the
// Direct3D 9 device, the TM Horizon bridge) answers "not there" the way an older Horizon host would: see
// sdk/opentmf/README.md. hzot::host() gives the OpenTMF table for what Horizon does not have (car state, ghosts, HTTP).
#pragma once

#ifndef __cplusplus
#error "horizon_on_opentmf.h is C++"
#endif

#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <deque>
#include <exception>
#include <list>
#include <mutex>
#include <string>

#include "horizon_plugin.h"
#include "opentmf_plugin.h"

static_assert(sizeof(void*) == 8, "OpenTMF is 64-bit only");

// The numbers both ABIs share (opentmf_plugin.h promises them; a change on either side stops the build here).
static_assert(int(HORIZON_EVENT_MAP_LOADED) == int(OTMF_EVENT_MAP_LOADED) && int(HORIZON_EVENT_GAME_STATE) == int(OTMF_EVENT_GAME_STATE) &&
                  int(HORIZON_EVENT_REPLAY_SAVED) == int(OTMF_EVENT_REPLAY_SAVED) && int(HORIZON_EVENT_FINISH) == int(OTMF_EVENT_FINISH),
              "event numbers");
static_assert(HORIZON_OK == OTMF_OK && HORIZON_ERR_NOT_SUPPORTED == OTMF_ERR_NOT_SUPPORTED && HORIZON_ERR_WRONG_STATE == OTMF_ERR_WRONG_STATE &&
                  HORIZON_ERR_BLOCKED_ONLINE == OTMF_ERR_BLOCKED_ONLINE && HORIZON_ERR_INVALID_ARG == OTMF_ERR_INVALID_ARG &&
                  HORIZON_ERR_FAILED == OTMF_ERR_FAILED && HORIZON_ERR_BUSY == OTMF_ERR_BUSY && HORIZON_ERR_WRONG_MAP == OTMF_ERR_WRONG_MAP &&
                  HORIZON_OK_GHOST_AT_RESTART == OTMF_OK_GHOST_AT_RESTART,
              "results");
static_assert(int(HORIZON_STATE_UNKNOWN) == int(OTMF_STATE_UNKNOWN) && int(HORIZON_STATE_LOADING) == int(OTMF_STATE_LOADING) && int(HORIZON_STATE_REPLAY) == int(OTMF_STATE_REPLAY) &&
                  int(HORIZON_STATE_EDITOR) == int(OTMF_STATE_EDITOR) && int(HORIZON_STATE_SOLO_RACE) == int(OTMF_STATE_SOLO_RACE),
              "game states");
static_assert(int(HORIZON_MODE_SOLO) == int(OTMF_MODE_SOLO) && int(HORIZON_MODE_REPLAY) == int(OTMF_MODE_REPLAY) && int(HORIZON_MODE_EDITOR_TEST) == int(OTMF_MODE_EDITOR_TEST),
              "play modes");
static_assert(HORIZON_PANEL_MENU_PAGE == OTMF_PANEL_MENU_PAGE && HORIZON_PANEL_HUD == OTMF_PANEL_HUD &&
                  HORIZON_PANEL_START_HIDDEN == OTMF_PANEL_START_HIDDEN && HORIZON_PANEL_NO_BACKGROUND == OTMF_PANEL_NO_BACKGROUND &&
                  HORIZON_PANEL_SQUARE == OTMF_PANEL_SQUARE && HORIZON_PANEL_OWN_TABS == OTMF_PANEL_OWN_TABS &&
                  HORIZON_PANEL_ON_MAP == OTMF_PANEL_ON_MAP && HORIZON_PANEL_IN_RACE == OTMF_PANEL_IN_RACE &&
                  HORIZON_PANEL_VIDEO == OTMF_PANEL_VIDEO && HORIZON_PANEL_VIDEO_ON == OTMF_PANEL_VIDEO_ON,
              "panel flags");
static_assert(HORIZON_TOAST_INFO == OTMF_TOAST_INFO && HORIZON_TOAST_OK == OTMF_TOAST_OK && HORIZON_TOAST_WARN == OTMF_TOAST_WARN &&
                  HORIZON_TOAST_ERROR == OTMF_TOAST_ERROR && HORIZON_TOAST_IMPORTANT == OTMF_TOAST_IMPORTANT,
              "toasts");
static_assert(HORIZON_HOST_FLAG_CAPTURE == OTMF_HOST_FLAG_CAPTURE && HORIZON_HOST_FLAG_PHOTO == OTMF_HOST_FLAG_PHOTO &&
                  HORIZON_HOST_FLAG_LAYOUT == OTMF_HOST_FLAG_LAYOUT,
              "host flags");
static_assert(HORIZON_THEME_STADIUM == OTMF_THEME_STADIUM && HORIZON_THEME_EXCHANGE == OTMF_THEME_EXCHANGE &&
                  HORIZON_THEME_CLASSIC == OTMF_THEME_CLASSIC && HORIZON_STYLE_UPPER_LABELS == OTMF_STYLE_UPPER_LABELS &&
                  HORIZON_MENU_FULLSCREEN == OTMF_MENU_FULLSCREEN && HORIZON_MENU_BLUR == OTMF_MENU_BLUR,
              "theme constants");
static_assert(HORIZON_LOG_DEBUG == OTMF_LOG_DEBUG && HORIZON_LOG_ERROR == OTMF_LOG_ERROR, "log levels");
static_assert(HORIZON_VIDEO_EXPORT == OTMF_VIDEO_EXPORT && HORIZON_VIDEO_PHOTO == OTMF_VIDEO_PHOTO, "video kinds");
static_assert(HORIZON_PLAY_ADD_GHOST == OTMF_PLAY_ADD_GHOST, "play_map_file flag");
static_assert(HORIZON_VARIANT_NATIONS == OTMF_VARIANT_NATIONS && HORIZON_VARIANT_UNITED == OTMF_VARIANT_UNITED, "variants");
static_assert(HORIZON_FLAG_SOLO_ONLY == OTMF_FLAG_SOLO_ONLY && HORIZON_FLAG_ONLINE_OK == OTMF_FLAG_ONLINE_OK &&
                  HORIZON_FLAG_LIVE_TOGGLE == OTMF_FLAG_LIVE_TOGGLE,
              "plugin flags");

// Same layout on 64-bit, field for field (so the conversions below copy prefixes).
#define HZOT_SAME_OFFSET(H, O, f) static_assert(offsetof(H, f) == offsetof(O, f), #H "." #f)
HZOT_SAME_OFFSET(HorizonStyle, OtmfStyle, accent);
HZOT_SAME_OFFSET(HorizonStyle, OtmfStyle, scale);
HZOT_SAME_OFFSET(HorizonStyle, OtmfStyle, font_body);
HZOT_SAME_OFFSET(HorizonStyle, OtmfStyle, theme);
HZOT_SAME_OFFSET(HorizonStyle, OtmfStyle, behind);
HZOT_SAME_OFFSET(HorizonStyle, OtmfStyle, font_small);
HZOT_SAME_OFFSET(HorizonStyle, OtmfStyle, menu_flags);
HZOT_SAME_OFFSET(HorizonStyle, OtmfStyle, menu_tint);
HZOT_SAME_OFFSET(HorizonStyle, OtmfStyle, menu_blur);
HZOT_SAME_OFFSET(HorizonStyle, OtmfStyle, menu_blur_w);
HZOT_SAME_OFFSET(HorizonStyle, OtmfStyle, font_display);
HZOT_SAME_OFFSET(HorizonStyle, OtmfStyle, widget_alpha);
HZOT_SAME_OFFSET(HorizonStyle, OtmfStyle, card);
static_assert(sizeof(HorizonStyle) == offsetof(OtmfStyle, font_game), "HorizonStyle = OtmfStyle up to card");
HZOT_SAME_OFFSET(HorizonUiMetrics, OtmfUiMetrics, scale);
HZOT_SAME_OFFSET(HorizonUiMetrics, OtmfUiMetrics, page_h);
static_assert(sizeof(HorizonUiMetrics) == offsetof(OtmfUiMetrics, dpi_scale), "HorizonUiMetrics = OtmfUiMetrics up to page_h");
HZOT_SAME_OFFSET(HorizonMapInfo, OtmfMapInfo, environment);
HZOT_SAME_OFFSET(HorizonMapInfo, OtmfMapInfo, is_stunts);
static_assert(sizeof(HorizonMapInfo) == offsetof(OtmfMapInfo, name_formatted), "HorizonMapInfo = OtmfMapInfo up to is_stunts");
HZOT_SAME_OFFSET(HorizonEvent, OtmfEvent, game_state);
HZOT_SAME_OFFSET(HorizonEvent, OtmfEvent, map);
HZOT_SAME_OFFSET(HorizonEvent, OtmfEvent, source);
static_assert(sizeof(HorizonVideoFrame) == sizeof(OtmfVideoFrame), "video frame");
HZOT_SAME_OFFSET(HorizonVideoFrame, OtmfVideoFrame, scale);
#undef HZOT_SAME_OFFSET

// The plugin's functions (horizon_plugin.h names). Declared here so the adapter needs no HORIZON_PLUGIN_BUILD.
extern "C" {
const HorizonPluginInfo* HORIZON_CALL HorizonPlugin_Info(void);
int32_t HORIZON_CALL HorizonPlugin_Init(const HorizonHostApi* host);
void HORIZON_CALL HorizonPlugin_Shutdown(void);
void HORIZON_CALL HorizonPlugin_DrawMenu(void);
void HORIZON_CALL HorizonPlugin_DrawOverlay(void);
void HORIZON_CALL HorizonPlugin_OnEvent(const HorizonEvent* e);
void HORIZON_CALL HorizonPlugin_SetEnabled(int32_t enabled);
}
#ifdef HZOT_ON_FRAME
void hzot_on_frame(const OtmfFrameInfo* frame);
#endif

namespace hzot {

// OpenTMF's table and this plugin's handle (NULL before otmf_plugin_init): for what Horizon's ABI does not have.
const OtmfHostApi* host();
OtmfPluginHandle plugin();
// True after a call into the plugin failed (exception): it gets no more calls until it is loaded again.
bool failed();
// Fingers instead of a mouse (OtmfUiMetrics.touch, phones): small click areas need more room.
bool touch();

} // namespace hzot

#ifdef HORIZON_ON_OPENTMF_IMPLEMENTATION

#if defined(IMGUI_VERSION_NUM) && !defined(HZOT_NO_IMGUI_CHECK)
#include "opentmf_imgui.h"
#define HZOT_IMGUI 1
#endif

namespace hzot {
namespace detail {

const OtmfHostApi* g_otmf = nullptr;
HorizonHostApi g_api = {};
bool g_failed = false;
bool g_imguiOk = true;   // the layout check (opentmf_imgui.h) passed, or the adapter does not draw
std::string g_dataFolder;
std::wstring g_dataFolderW;
HorizonStyle g_style = {};
HorizonUiMetrics g_metrics = {};
HorizonGameInfo g_game = {};
std::string g_gameFolder, g_userFolder, g_installFolder;
HorizonVideoFrame g_video = {};

OtmfPluginHandle self() { return g_otmf ? g_otmf->plugin : nullptr; }

void logText(int32_t level, const char* text) {
    if (g_otmf && g_otmf->log) g_otmf->log(self(), level, text);
}

// After a failed call: log once, tell the player, no more calls.
void fail(const char* where, const char* what) {
    if (g_failed) return;
    g_failed = true;
    char line[512];
    std::snprintf(line, sizeof(line), "stopped: %s failed (%s)", where, what ? what : "unknown exception");
    logText(OTMF_LOG_ERROR, line);
    if (g_otmf && g_otmf->notify) {
        const HorizonPluginInfo* info = HorizonPlugin_Info();
        OtmfToast t = {};
        t.size = sizeof(t);
        t.kind = OTMF_TOAST_ERROR;
        t.title = info && info->name ? info->name : "Plugin";
        t.text = "Stopped after an error. Details in the log.";
        g_otmf->notify(self(), &t);
    }
    // ABI v1 revision 2 (OpenTMF 33c27b9): ask the host to switch the plugin off and list it as failed. A host whose
    // table ends before the entry (or leaves it NULL) gets nothing; g_failed above is the fallback.
    if (g_otmf && g_otmf->size >= offsetof(OtmfHostApi, disable_self) + sizeof(g_otmf->disable_self) && g_otmf->disable_self) {
        char reason[512];
        std::snprintf(reason, sizeof(reason), "%s failed (%s)", where, what ? what : "unknown exception");
        g_otmf->disable_self(self(), reason);
    }
}

// OTMF_GUARD: no exception leaves a call into the plugin.
template <class F>
bool guard(const char* where, F&& f) {
    if (g_failed) return false;
    try {
        f();
        return true;
    } catch (const std::exception& e) {
        fail(where, e.what());
    } catch (...) {
        fail(where, nullptr);
    }
    return false;
}

// Windows paths as Horizon gives them (backslashes, trailing one); elsewhere as OpenTMF gives them.
std::string nativeFolder(const char* p) {
    std::string s = p ? p : "";
#ifdef _WIN32
    for (char& c : s)
        if (c == '/') c = '\\';
    if (!s.empty() && s.back() != '\\') s += '\\';
#else
    if (!s.empty() && s.back() != '/') s += '/';
#endif
    return s;
}

std::wstring widen(const std::string& s) {
    std::wstring out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp = 0xFFFD;
        size_t n = 1;
        if (c < 0x80) cp = c;
        else if ((c >> 5) == 0x6 && i + 1 < s.size()) cp = ((c & 0x1Fu) << 6) | (s[i + 1] & 0x3Fu), n = 2;
        else if ((c >> 4) == 0xE && i + 2 < s.size()) cp = ((c & 0x0Fu) << 12) | ((s[i + 1] & 0x3Fu) << 6) | (s[i + 2] & 0x3Fu), n = 3;
        else if ((c >> 3) == 0x1E && i + 3 < s.size())
            cp = ((c & 0x07u) << 18) | ((s[i + 1] & 0x3Fu) << 12) | ((s[i + 2] & 0x3Fu) << 6) | (s[i + 3] & 0x3Fu), n = 4;
        i += n;
        if (sizeof(wchar_t) == 2 && cp > 0xFFFF) {
            cp -= 0x10000;
            out += static_cast<wchar_t>(0xD800 + (cp >> 10));
            out += static_cast<wchar_t>(0xDC00 + (cp & 0x3FF));
        } else {
            out += static_cast<wchar_t>(cp);
        }
    }
    return out;
}

// ---- trampolines: Horizon callbacks behind a guard
struct Call {
    HorizonCallback fn;
    void* user;
    const char* where;
    std::string key; // panels: the panel's key
};
std::mutex g_callsLock;
std::list<Call> g_hotkeys;           // stable addresses, kept until shutdown
std::list<Call> g_panels;            // one per panel key
void callTrampoline(void* p) {
    Call* c = static_cast<Call*>(p);
    guard(c->where, [&] { c->fn(c->user); });
}
// run_on_game_thread: the calls wait in a list of my own and OpenTMF's queue only says when. OpenTMF drops what it was
// handed once the plugin is switched off; on Horizon queued calls still run then, and plugins count on it (they free the
// user pointer and reset "busy" there). cbSetEnabled and cbShutdown run what is left.
std::deque<Call> g_queue; // under g_callsLock
void runQueued(int rounds) {
    for (int i = 0; i < rounds; i++) {
        std::deque<Call> now;
        {
            std::lock_guard<std::mutex> lock(g_callsLock);
            now.swap(g_queue);
        }
        if (now.empty()) return;
        for (const Call& c : now) guard(c.where, [&] { c.fn(c.user); });
    }
}
void queuedTrampoline(void*) { runQueued(1); }

// ---- the HorizonHostApi entries
void HORIZON_CALL tLog(HorizonPluginHandle, int32_t level, const char* fmt, ...) {
    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof(line), fmt ? fmt : "", ap);
    va_end(ap);
    logText(level, line);
}
int32_t HORIZON_CALL tGetString(HorizonPluginHandle, const char* key, const char* fallback, char* out, uint32_t size) {
    if (!out || !size) return 0;
    const int32_t n = g_otmf->get_string(self(), key, fallback, out, size);
    if (n < 0) return 0;
    return n < static_cast<int32_t>(size - 1) ? n : static_cast<int32_t>(size - 1); // Horizon: the length written
}
void HORIZON_CALL tSetString(HorizonPluginHandle, const char* k, const char* v) { g_otmf->set_string(self(), k, v); }
int32_t HORIZON_CALL tGetInt(HorizonPluginHandle, const char* k, int32_t fb) { return g_otmf->get_int(self(), k, fb); }
void HORIZON_CALL tSetInt(HorizonPluginHandle, const char* k, int32_t v) { g_otmf->set_int(self(), k, v); }
float HORIZON_CALL tGetFloat(HorizonPluginHandle, const char* k, float fb) { return g_otmf->get_float(self(), k, fb); }
void HORIZON_CALL tSetFloat(HorizonPluginHandle, const char* k, float v) { g_otmf->set_float(self(), k, v); }
const char* HORIZON_CALL tDataFolder(HorizonPluginHandle) {
    if (g_dataFolder.empty()) g_dataFolder = nativeFolder(g_otmf->data_folder(self()));
    return g_dataFolder.c_str();
}
const wchar_t* HORIZON_CALL tDataFolderW(HorizonPluginHandle h) {
    if (g_dataFolderW.empty()) g_dataFolderW = widen(tDataFolder(h));
    return g_dataFolderW.c_str();
}
void* HORIZON_CALL tImguiContext(void) { return g_imguiOk ? g_otmf->imgui_context() : nullptr; }
int32_t HORIZON_CALL tImguiVersion(void) { return g_imguiOk ? g_otmf->imgui_version() : 0; } // 0: attach fails
void HORIZON_CALL tImguiAllocators(void** a, void** f, void** u) { g_otmf->imgui_allocators(a, f, u); }
const HorizonStyle* HORIZON_CALL tStyle(void) {
    const OtmfStyle* s = g_otmf->style ? g_otmf->style() : nullptr;
    if (!s) return nullptr;
    const size_t n = s->size < sizeof(HorizonStyle) ? s->size : sizeof(HorizonStyle);
    g_style = HorizonStyle{};
    std::memcpy(&g_style, s, n); // the same layout up to card; menu_blur: uint64_t -> void*, same bits on 64-bit
    g_style.size = static_cast<uint32_t>(n);
    return &g_style;
}
const HorizonGameInfo* HORIZON_CALL tGameInfo(void) {
    const OtmfGameInfo* g = g_otmf->game_info ? g_otmf->game_info() : nullptr;
    if (!g) return nullptr;
    g_gameFolder = nativeFolder(g->game_folder);
    g_userFolder = nativeFolder(g->user_folder);
    g_installFolder = nativeFolder(g->install_folder);
    g_game = HorizonGameInfo{};
    g_game.size = sizeof(g_game);
#ifdef HZOT_GAME_ID
    g_game.game = HZOT_GAME_ID;
#else
    g_game.game = g->game; // OTMF_GAME_OPENTMF (0x20): not one of the HORIZON_GAME_* bits
#endif
    g_game.game_name = g->game_name ? g->game_name : "OpenTMF";
    g_game.exe_version = g->host_version ? g->host_version : "";
    g_game.exe_sha256 = "";
    g_game.exe_timestamp = 0;
    g_game.exe_base = 0;
    g_game.language = g->language ? g->language : "";
    g_game.game_folder = g_gameFolder.c_str();
    g_game.user_folder = g_userFolder.c_str();
    g_game.host_version = g->host_version ? g->host_version : "";
    g_game.loader = 0;
    g_game.safe_mode = g->safe_mode;
    g_game.variant = OTMF_HAS(OtmfGameInfo, g, variant) ? g->variant : 0;
    g_game.install_folder = g_installFolder.c_str();
    return &g_game;
}
void* HORIZON_CALL tEnginePointer(uint32_t) { return nullptr; }
int32_t HORIZON_CALL tRegisterHotkey(HorizonPluginHandle, const char* action, const char* name, const char* key, HorizonCallback cb, void* user) {
    if (!cb) return g_otmf->register_hotkey(self(), action, name, key, nullptr, nullptr);
    std::lock_guard<std::mutex> lock(g_callsLock);
    g_hotkeys.push_back(Call{cb, user, "a hotkey", std::string()});
    return g_otmf->register_hotkey(self(), action, name, key, &callTrampoline, &g_hotkeys.back());
}
const char* HORIZON_CALL tHotkeyText(HorizonPluginHandle, int32_t h) { return g_otmf->hotkey_text(self(), h); }
uint32_t g_subscribed = 0;
void HORIZON_CALL tSubscribe(HorizonPluginHandle, uint32_t mask) {
    g_subscribed = mask;
    g_otmf->subscribe(self(), mask);
}
void HORIZON_CALL tPostReplaySaved(HorizonPluginHandle, const char* path) { g_otmf->post_replay_saved(self(), path); }
HorizonResult HORIZON_CALL tPlayMapFile(HorizonPluginHandle, const char* path, uint32_t flags) { return g_otmf->play_map_file(self(), path, flags); }
HorizonResult HORIZON_CALL tReturnToMenu(HorizonPluginHandle) { return g_otmf->return_to_menu(self()); }
int32_t HORIZON_CALL tGameState(void) { return g_otmf->get_game_state(); }
int32_t HORIZON_CALL tIsOnline(void) { return g_otmf->is_online(); }
int32_t HORIZON_CALL tActionsAllowed(HorizonPluginHandle) { return g_otmf->actions_allowed(self()); }
void HORIZON_CALL tRunOnGameThread(HorizonPluginHandle, HorizonCallback cb, void* user) {
    if (!cb) return;
    {
        std::lock_guard<std::mutex> lock(g_callsLock);
        g_queue.push_back(Call{cb, user, "a queued call", std::string()});
    }
    g_otmf->run_on_game_thread(self(), &queuedTrampoline, nullptr);
}
void* HORIZON_CALL tDevice(void) { return nullptr; } // no Direct3D 9 device: OpenTMF does not hand out its GPU device
void HORIZON_CALL tSetDeviceCallbacks(HorizonPluginHandle, const HorizonDeviceCallbacks*) {
    logText(OTMF_LOG_WARN, "set_device_callbacks: not available on OpenTMF (no Direct3D 9 device)");
}
int32_t HORIZON_CALL tMenuOpen(void) { return g_otmf->menu_open(); }
void HORIZON_CALL tRestartNote(HorizonPluginHandle, const char* why) { g_otmf->request_restart_note(self(), why); }
int32_t HORIZON_CALL tReflectOffset(const char*, const char*) { return -1; }
void* HORIZON_CALL tReflectMethod(const char*, const char*) { return nullptr; }
uint64_t HORIZON_CALL tCreateTexture(HorizonPluginHandle, uint32_t w, uint32_t h, const void* rgba) {
    return g_otmf->create_texture_rgba(self(), w, h, rgba);
}
void HORIZON_CALL tReleaseTexture(HorizonPluginHandle, uint64_t t) { g_otmf->release_texture(self(), t); }
HorizonResult HORIZON_CALL tSaveReplay(HorizonPluginHandle, const char* name) { return g_otmf->save_replay(self(), name); }
HorizonResult HORIZON_CALL tRegisterPanel(HorizonPluginHandle, const HorizonPanelDef* def) {
    if (!def || def->size < offsetof(HorizonPanelDef, default_x) || !def->draw) return HORIZON_ERR_INVALID_ARG;
    OtmfPanelDef d = {};
    d.size = sizeof(d);
    d.key = def->key;
    d.title = def->title;
    d.icon = def->icon;
    d.flags = def->flags;
    if (def->size >= offsetof(HorizonPanelDef, default_h) + sizeof(float)) {
        d.default_x = def->default_x;
        d.default_y = def->default_y;
        d.default_w = def->default_w;
        d.default_h = def->default_h;
    }
    if (def->size >= offsetof(HorizonPanelDef, default_bg) + sizeof(int32_t)) d.default_bg = def->default_bg;
    Call* c = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_callsLock);
        const std::string key = def->key ? def->key : "";
        for (Call& p : g_panels)
            if (p.key == key) c = &p; // registered again (other flags, another place): the same entry
        if (!c) {
            g_panels.push_back(Call{nullptr, nullptr, "a panel", key});
            c = &g_panels.back();
        }
        c->fn = def->draw;
        c->user = def->user;
    }
    d.draw = &callTrampoline;
    d.user = c;
    return g_otmf->register_panel(self(), &d);
}
void HORIZON_CALL tUnregisterPanel(HorizonPluginHandle, const char* key) { g_otmf->unregister_panel(self(), key); }
int32_t HORIZON_CALL tPanelVisible(HorizonPluginHandle, const char* key) { return g_otmf->panel_visible(self(), key); }
void HORIZON_CALL tSetHostFlag(HorizonPluginHandle, uint32_t flag, int32_t on) { g_otmf->set_host_flag(self(), flag, on); }
uint32_t HORIZON_CALL tHostFlags(void) { return g_otmf->host_flags(); }
HorizonResult HORIZON_CALL tOpenPage(HorizonPluginHandle, const char* key) { return g_otmf->open_page(self(), key); }
void HORIZON_CALL tNotify(HorizonPluginHandle, const HorizonToast* t) {
    if (!t) return;
    OtmfToast o = {};
    o.size = sizeof(o);
    o.kind = t->kind;
    o.title = t->title;
    o.text = t->text;
    o.icon = t->icon;
    o.duration_ms = t->duration_ms;
    o.flags = t->flags;
    g_otmf->notify(self(), &o);
}
HorizonResult HORIZON_CALL tBridgeRequest(HorizonPluginHandle, const char*, const char*, const void*, uint32_t, HorizonBridgeCallback, void*) {
    return HORIZON_ERR_NOT_SUPPORTED; // no TM Horizon bridge: use hzot::host()->http_request
}
int32_t HORIZON_CALL tBridgeState(void) { return HORIZON_BRIDGE_OFF; }
const HorizonUiMetrics* HORIZON_CALL tUiMetrics(void) {
    const OtmfUiMetrics* m = g_otmf->ui_metrics ? g_otmf->ui_metrics() : nullptr;
    if (!m) return nullptr;
    const size_t n = m->size < sizeof(HorizonUiMetrics) ? m->size : sizeof(HorizonUiMetrics);
    g_metrics = HorizonUiMetrics{};
    std::memcpy(&g_metrics, m, n);
    g_metrics.size = static_cast<uint32_t>(n);
    return &g_metrics;
}
HorizonResult HORIZON_CALL tSuspendWidgets(HorizonPluginHandle, const char* id, const char* prefix, int32_t on) {
    return g_otmf->suspend_widgets(self(), id, prefix, on);
}
HorizonResult HORIZON_CALL tSelectPanel(HorizonPluginHandle, const char* key) { return g_otmf->select_panel(self(), key); }
const HorizonVideoFrame* HORIZON_CALL tVideoFrame(void) {
    const OtmfVideoFrame* v = g_otmf->video_frame ? g_otmf->video_frame() : nullptr;
    if (!v) return nullptr;
    const size_t n = v->size < sizeof(HorizonVideoFrame) ? v->size : sizeof(HorizonVideoFrame);
    g_video = HorizonVideoFrame{};
    std::memcpy(&g_video, v, n);
    g_video.size = static_cast<uint32_t>(n);
    return &g_video;
}

void buildApi() {
    HorizonHostApi& a = g_api;
    a = HorizonHostApi{};
    a.abi = HORIZON_ABI;
    a.size = sizeof(HorizonHostApi);
    a.abi_minor = HORIZON_ABI_MINOR;
    a.plugin = reinterpret_cast<HorizonPluginHandle>(self());
    a.log = &tLog;
    a.get_string = &tGetString;
    a.set_string = &tSetString;
    a.get_int = &tGetInt;
    a.set_int = &tSetInt;
    a.get_float = &tGetFloat;
    a.set_float = &tSetFloat;
    a.data_folder = &tDataFolder;
    a.data_folder_w = &tDataFolderW;
    a.imgui_context = &tImguiContext;
    a.imgui_version = &tImguiVersion;
    a.imgui_allocators = &tImguiAllocators;
    a.style = &tStyle;
    a.game_info = &tGameInfo;
    a.engine_pointer = &tEnginePointer;
    a.register_hotkey = &tRegisterHotkey;
    a.hotkey_text = &tHotkeyText;
    a.subscribe = &tSubscribe;
    a.post_replay_saved = &tPostReplaySaved;
    a.play_map_file = &tPlayMapFile;
    a.return_to_menu = &tReturnToMenu;
    a.get_game_state = &tGameState;
    a.is_online = &tIsOnline;
    a.actions_allowed = &tActionsAllowed;
    a.run_on_game_thread = &tRunOnGameThread;
    a.device = &tDevice;
    a.set_device_callbacks = &tSetDeviceCallbacks;
    a.menu_open = &tMenuOpen;
    a.request_restart_note = &tRestartNote;
    a.reflect_offset = &tReflectOffset;
    a.reflect_method = &tReflectMethod;
    a.create_texture_rgba = &tCreateTexture;
    a.release_texture = &tReleaseTexture;
    a.save_replay = &tSaveReplay;
    a.register_panel = &tRegisterPanel;
    a.unregister_panel = &tUnregisterPanel;
    a.panel_visible = &tPanelVisible;
    a.set_host_flag = &tSetHostFlag;
    a.host_flags = &tHostFlags;
    a.open_page = &tOpenPage;
    a.notify = &tNotify;
    a.bridge_request = &tBridgeRequest;
    a.bridge_state = &tBridgeState;
    a.ui_metrics = &tUiMetrics;
    a.suspend_widgets = &tSuspendWidgets;
    a.select_panel = &tSelectPanel;
    a.video_frame = &tVideoFrame;
}

// ---- events: OtmfEvent -> HorizonEvent (the map converted too)
HorizonMapInfo g_eventMap = {};
#ifdef HZOT_ON_EVENT
std::string g_seenMap;     // the map of the last MAP_LOADED, "" after MENU_ENTERED
int32_t g_seenState = -1;  // the state of the last GAME_STATE
std::string mapKey(const OtmfMapInfo* m) {
    if (!m) return std::string();
    return std::string(m->uid ? m->uid : "") + "|" + (m->path ? m->path : "") + "|" + (m->name ? m->name : "");
}
#endif
void cbOnEvent(const OtmfEvent* e) {
#ifdef HZOT_ON_EVENT
    if (!e || g_failed) return;
    if (e->type == OTMF_EVENT_MAP_LOADED) g_seenMap = mapKey(OTMF_HAS(OtmfEvent, e, map) ? e->map : nullptr);
    else if (e->type == OTMF_EVENT_MENU_ENTERED) g_seenMap.clear();
    else if (e->type == OTMF_EVENT_GAME_STATE) g_seenState = static_cast<int32_t>(e->game_state);
    HorizonEvent h = {};
    const size_t n = e->size < offsetof(HorizonEvent, engine_race) ? e->size : offsetof(HorizonEvent, engine_race);
    std::memcpy(&h, e, n);
    h.size = sizeof(h);
    h.map = nullptr;
    if (OTMF_HAS(OtmfEvent, e, map) && e->map) {
        const OtmfMapInfo* m = e->map;
        g_eventMap = HorizonMapInfo{};
        std::memcpy(&g_eventMap, m, m->size < sizeof(HorizonMapInfo) ? m->size : sizeof(HorizonMapInfo));
        g_eventMap.size = sizeof(HorizonMapInfo);
        h.map = &g_eventMap;
    }
    // engine_race, engine_replay, engine_challenge stay NULL (no engine objects on OpenTMF)
    guard("on_event", [&] { HorizonPlugin_OnEvent(&h); });
#else
    (void)e;
#endif
}
// OpenTMF sends a plugin that is switched off no events and does not repeat them when it is on again. What the plugin
// missed and would stay wrong until the next map: the game state, the map (or that it is back in the menu).
void catchUp() {
#ifdef HZOT_ON_EVENT
    if (g_failed || !g_otmf->get_game_state) return;
    const int32_t state = g_otmf->get_game_state();
    const OtmfMapInfo* map = g_otmf->current_map ? g_otmf->current_map(self()) : nullptr;
    OtmfEvent e = {};
    e.size = sizeof(e);
    e.play_mode = state == OTMF_STATE_REPLAY ? OTMF_MODE_REPLAY : OTMF_MODE_SOLO;
    e.game_state = state;
    e.map = map;
    e.time_ms = -1;
    e.checkpoint_index = -1;
    e.respawns = -1;
    e.speed_kmh = -1.0f;
    e.is_local_player = 1;
    auto send = [&](auto type) {
        e.type = type;
        if (g_subscribed & (1u << type)) cbOnEvent(&e);
    };
    if (state != g_seenState) send(OTMF_EVENT_GAME_STATE);
    if (map && mapKey(map) != g_seenMap) send(OTMF_EVENT_MAP_LOADED);
    else if (!map && !g_seenMap.empty() && state == OTMF_STATE_MAIN_MENU) send(OTMF_EVENT_MENU_ENTERED);
#endif
}
void cbShutdown() {
    runQueued(8); // as Horizon: queued calls run before Shutdown
    if (!g_failed) guard("shutdown", [] { HorizonPlugin_Shutdown(); });
    std::lock_guard<std::mutex> lock(g_callsLock);
    g_hotkeys.clear();
    g_panels.clear();
    g_queue.clear();
}
// Always registered, also for a plugin without HorizonPlugin_SetEnabled: the queued calls and the missed map.
void cbSetEnabled(int32_t on) {
    if (on) runQueued(8);
#ifdef HZOT_SET_ENABLED
    guard("set_enabled", [&] { HorizonPlugin_SetEnabled(on); });
#endif
    if (on) catchUp();
    else runQueued(8);
}
#ifdef HZOT_DRAW_MENU
void cbDrawMenu() { guard("draw_menu", [] { HorizonPlugin_DrawMenu(); }); }
#endif
#ifdef HZOT_DRAW_OVERLAY
void cbDrawOverlay() { guard("draw_overlay", [] { HorizonPlugin_DrawOverlay(); }); }
#endif
#ifdef HZOT_ON_FRAME
void cbOnFrame(const OtmfFrameInfo* f) { guard("on_frame", [&] { hzot_on_frame(f); }); }
#endif

uint32_t capsFrom(uint32_t h) {
    uint32_t c = 0;
    if (h & HORIZON_CAP_MENU) c |= OTMF_CAP_MENU;
    if (h & HORIZON_CAP_OVERLAY) c |= OTMF_CAP_OVERLAY;
    if (h & HORIZON_CAP_GAME_EVENTS) c |= OTMF_CAP_GAME_EVENTS;
    if (h & HORIZON_CAP_GAME_CONTROL) c |= OTMF_CAP_GAME_CONTROL;
    // Horizon gives panels and toasts to every plugin; OpenTMF ties them to CAP_OVERLAY ("ui" permission)
    if (h & (HORIZON_CAP_MENU | HORIZON_CAP_OVERLAY)) c |= OTMF_CAP_OVERLAY;
#ifdef HZOT_EXTRA_CAPS
    c |= (HZOT_EXTRA_CAPS);
#endif
    return c; // HORIZON_CAP_DEVICE has no counterpart
}

OtmfPluginInfo g_info = {};

} // namespace detail

const OtmfHostApi* host() { return detail::g_otmf; }
OtmfPluginHandle plugin() { return detail::self(); }
bool failed() { return detail::g_failed; }
bool touch() {
    const OtmfUiMetrics* m = detail::g_otmf && detail::g_otmf->ui_metrics ? detail::g_otmf->ui_metrics() : nullptr;
    return m && OTMF_HAS(OtmfUiMetrics, m, touch) && m->touch != 0;
}

} // namespace hzot

extern "C" OTMF_EXPORT const OtmfPluginInfo* otmf_plugin_info(void) {
    using namespace hzot::detail;
    const HorizonPluginInfo* h = nullptr;
    try {
        h = HorizonPlugin_Info();
    } catch (...) {
        h = nullptr;
    }
    if (!h) return nullptr;
    g_info = OtmfPluginInfo{};
    g_info.size = sizeof(g_info);
    g_info.abi = OTMF_ABI;
    g_info.abi_minor = OTMF_ABI_MINOR;
    g_info.id = h->id;
    g_info.name = h->name;
    g_info.version = h->version;
    g_info.caps = capsFrom(h->caps);
    g_info.flags = h->flags & (OTMF_FLAG_SOLO_ONLY | OTMF_FLAG_ONLINE_OK | OTMF_FLAG_LIVE_TOGGLE);
    g_info.author = h->author;
    g_info.description = h->description;
    return &g_info;
}

extern "C" OTMF_EXPORT int32_t otmf_plugin_init(const OtmfHostApi* host, OtmfPluginCallbacks* out) {
    using namespace hzot::detail;
    if (!host || host->abi != OTMF_ABI || !out) return 1;
    g_otmf = host;
    g_failed = false;
#ifdef HZOT_IMGUI
    // the layout check horizon_imgui_attach does not do; on a mismatch the plugin's own attach fails (no UI)
    g_imguiOk = otmf_imgui_attach(host);
    if (!g_imguiOk) logText(OTMF_LOG_WARN, "Dear ImGui of this plugin does not match OpenTMF's: no menu page or widgets");
#endif
    buildApi();
    const HorizonPluginInfo* info = HorizonPlugin_Info();
    if (info && (info->caps & HORIZON_CAP_DEVICE))
        logText(OTMF_LOG_WARN, "HORIZON_CAP_DEVICE: OpenTMF has no Direct3D 9 device; device() is NULL");
#if !defined(HZOT_DRAW_MENU)
    if (info && (info->caps & HORIZON_CAP_MENU)) logText(OTMF_LOG_WARN, "HORIZON_CAP_MENU set but HZOT_DRAW_MENU not defined");
#endif
#if !defined(HZOT_DRAW_OVERLAY)
    if (info && (info->caps & HORIZON_CAP_OVERLAY)) logText(OTMF_LOG_WARN, "HORIZON_CAP_OVERLAY set but HZOT_DRAW_OVERLAY not defined");
#endif
#if !defined(HZOT_ON_EVENT)
    if (info && (info->caps & HORIZON_CAP_GAME_EVENTS)) logText(OTMF_LOG_WARN, "HORIZON_CAP_GAME_EVENTS set but HZOT_ON_EVENT not defined");
#endif
    int32_t r = 1;
    if (!guard("init", [&] { r = HorizonPlugin_Init(&g_api); })) return 1;
    if (r != 0) return r;
    OtmfPluginCallbacks mine = {};
    mine.size = sizeof(mine);
    mine.shutdown = &cbShutdown;
    mine.set_enabled = &cbSetEnabled;
#ifdef HZOT_ON_EVENT
    mine.on_event = &cbOnEvent;
#endif
#ifdef HZOT_DRAW_MENU
    mine.draw_menu = &cbDrawMenu;
#endif
#ifdef HZOT_DRAW_OVERLAY
    mine.draw_overlay = &cbDrawOverlay;
#endif
#ifdef HZOT_ON_FRAME
    mine.on_frame = &cbOnFrame;
#endif
    otmf_fill_callbacks(out, &mine);
    return 0;
}

#endif // HORIZON_ON_OPENTMF_IMPLEMENTATION

// A stand-in for OpenTMF's plugin host (opentmf_plugin.h, DRAFT rev. 2): every OtmfHostApi entry, recording what the
// plugin does. Linked into one executable with a Horizon plugin and horizon_on_opentmf.h, it loads the plugin through
// otmf_plugin_info / otmf_plugin_init, sends events, draws a frame and checks the results. Exit code 0 = passed.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "imgui.h"
#include "opentmf_imgui.h"
#include "opentmf_plugin.h"

extern "C" const OtmfPluginInfo* otmf_plugin_info(void);
extern "C" int32_t otmf_plugin_init(const OtmfHostApi* host, OtmfPluginCallbacks* out);
extern "C" const char* hzot_test_last();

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
int32_t getString(OtmfPluginHandle p, const char* key, const char* fb, char* out, uint32_t size) {
    h(p);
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
    g_settings[k] = v;
}
int32_t getInt(OtmfPluginHandle p, const char* k, int32_t fb) {
    h(p);
    auto it = g_settings.find(k);
    return it == g_settings.end() ? fb : std::atoi(it->second.c_str());
}
void setInt(OtmfPluginHandle p, const char* k, int32_t v) {
    h(p);
    g_settings[k] = std::to_string(v);
}
float getFloat(OtmfPluginHandle p, const char*, float fb) {
    h(p);
    return fb;
}
void setFloat(OtmfPluginHandle p, const char*, float) { h(p); }
const char* dataFolder(OtmfPluginHandle p) {
    h(p);
    return "C:/OpenTMF/data/plugins/data/test/";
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
int32_t gameState() { return OTMF_STATE_SOLO_RACE; }
int32_t isOnline() { return 0; }
int32_t actionsAllowed(OtmfPluginHandle p) {
    h(p);
    return 1;
}
const OtmfMapInfo* currentMap(OtmfPluginHandle) { return nullptr; }
OtmfResult carState(OtmfPluginHandle, int32_t, OtmfCarState*) { return OTMF_ERR_NOT_SUPPORTED; }
int32_t cpTimes(OtmfPluginHandle, int32_t, int32_t*, int32_t) { return 0; }
int32_t players() { return 1; }
int32_t ghostCount(OtmfPluginHandle) { return 0; }
OtmfResult ghost(OtmfPluginHandle, int32_t, OtmfGhostInfo*) { return OTMF_ERR_INVALID_ARG; }
int32_t ghostCps(OtmfPluginHandle, int32_t, int32_t*, int32_t) { return 0; }
void subscribe(OtmfPluginHandle p, uint32_t mask) {
    h(p);
    g_subscribed = mask;
}
void subscribeEx(OtmfPluginHandle, uint64_t, uint32_t) {}
void postReplaySaved(OtmfPluginHandle, const char*) {}
OtmfResult playMap(OtmfPluginHandle, const char*, uint32_t) { return OTMF_ERR_WRONG_STATE; }
OtmfResult returnToMenu(OtmfPluginHandle) { return OTMF_OK; }
OtmfResult saveReplay(OtmfPluginHandle, const char*) { return OTMF_ERR_WRONG_STATE; }
void runOnGameThread(OtmfPluginHandle, OtmfCallback cb, void* user) { cb(user); }
int32_t registerHotkey(OtmfPluginHandle p, const char*, const char*, const char*, OtmfCallback cb, void* user) {
    h(p);
    g_hotkeyCb = cb;
    g_hotkeyUser = user;
    return 7;
}
const char* hotkeyText(OtmfPluginHandle, int32_t) { return "F7"; }
int32_t menuOpen() { return 1; }
void restartNote(OtmfPluginHandle, const char*) {}
uint64_t createTexture(OtmfPluginHandle, uint32_t, uint32_t, const void*) { return 0; }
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
    return a; // http_* and shader_* stay NULL: the adapter never calls them
}

void beginFrame() {
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1920, 1080);
    io.DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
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

    if (id == "hzot-test") {
        check((info->caps & (OTMF_CAP_MENU | OTMF_CAP_GAME_EVENTS | OTMF_CAP_OVERLAY | OTMF_CAP_NETWORK)) ==
                  (OTMF_CAP_MENU | OTMF_CAP_GAME_EVENTS | OTMF_CAP_OVERLAY | OTMF_CAP_NETWORK),
              "caps: menu, events, overlay (panels), extra network");
        check(cb.draw_menu && cb.on_event && !cb.draw_overlay && !cb.set_enabled, "only the callbacks it has");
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
    if (cb.shutdown) cb.shutdown();
    ImGui::DestroyContext();
    std::printf("%s: %d passed, %d failed\n", id.c_str(), g_pass, g_fail);
    return g_fail ? 1 : 0;
}

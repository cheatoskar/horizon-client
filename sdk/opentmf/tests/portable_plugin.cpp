// A small Horizon plugin in portable C++ (no Windows calls), built through horizon_on_opentmf.h. It uses the parts of
// horizon_plugin.h a typical plugin uses, and throws on request so the adapter's guard can be tested.
#define HORIZON_PLUGIN_BUILD
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

#include "imgui.h"
#include "horizon_imgui.h"
#include "horizon_plugin.h"

namespace {
const HorizonHostApi* g_host = nullptr;
bool g_imgui = false;
std::string g_last = "none";
int g_hotkey = 0;
int g_panelDraws = 0;

void HORIZON_CALL drawRun(void*) {
    g_panelDraws++;
    HorizonImGuiFrame frame(g_host);
    ImGui::Text("last: %s", g_last.c_str());
    if (g_host->get_int(g_host->plugin, "throw_in_panel", 0)) throw std::runtime_error("panel test throw");
}
void HORIZON_CALL onKey(void*) { g_last = "hotkey"; }
void HORIZON_CALL onQueued(void*) { g_last = "queued"; }
} // namespace

extern "C" {

static const HorizonPluginInfo kInfo = {HORIZON_ABI, "hzot-test", "Adapter test", "1.0.0", HORIZON_GAME_ALL,
                                        HORIZON_CAP_MENU | HORIZON_CAP_GAME_EVENTS, HORIZON_FLAG_ONLINE_OK | HORIZON_FLAG_LIVE_TOGGLE,
                                        "me", "Tests horizon_on_opentmf.h.", HORIZON_ABI_MINOR};

HORIZON_EXPORT const HorizonPluginInfo* HORIZON_CALL HorizonPlugin_Info(void) { return &kInfo; }

HORIZON_EXPORT int32_t HORIZON_CALL HorizonPlugin_Init(const HorizonHostApi* host) {
    if (!host || host->abi != HORIZON_ABI || host->size < sizeof(HorizonHostApi)) return 1;
    g_host = host;
    g_imgui = horizon_imgui_attach(host);
    host->log(host->plugin, HORIZON_LOG_INFO, "init: imgui %d, minor %u, folder %s", g_imgui ? 1 : 0, host->abi_minor, host->data_folder(host->plugin));
    char buf[8];
    const int32_t n = host->get_string(host->plugin, "long", "fallback-text", buf, sizeof(buf));
    host->log(host->plugin, HORIZON_LOG_INFO, "get_string %d '%s'", n, buf);
    const HorizonGameInfo* gi = host->game_info();
    host->log(host->plugin, HORIZON_LOG_INFO, "game 0x%x %s variant %u engine %s device %s bridge %d", gi ? gi->game : 0,
              gi ? gi->game_name : "?", gi ? gi->variant : 0, host->engine_pointer(HORIZON_ENGINE_APP) ? "yes" : "none",
              host->device() ? "yes" : "none", host->bridge_state());
    const HorizonStyle* st = host->style();
    if (HORIZON_STYLE_HAS(st, card)) host->log(host->plugin, HORIZON_LOG_INFO, "style theme %u scale %.2f card.a %.2f", st->theme, st->scale, st->card.a);
    g_hotkey = host->register_hotkey(host->plugin, "mark", "Mark", "F7", &onKey, nullptr);
    host->subscribe(host->plugin, HORIZON_EVENT_BIT(HORIZON_EVENT_MAP_LOADED) | HORIZON_EVENT_BIT(HORIZON_EVENT_FINISH));
    HorizonPanelDef def = {};
    def.size = sizeof(def);
    def.key = "run";
    def.title = "Run";
    def.flags = HORIZON_PANEL_HUD | HORIZON_PANEL_ON_MAP;
    def.draw = &drawRun;
    def.default_bg = 40;
    host->register_panel(host->plugin, &def);
    HorizonToast t = {};
    t.size = sizeof(t);
    t.kind = HORIZON_TOAST_OK;
    t.title = "Loaded";
    host->notify(host->plugin, &t);
    return 0;
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_Shutdown(void) { g_host = nullptr; }

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_OnEvent(const HorizonEvent* e) {
    if (e->type == HORIZON_EVENT_MAP_LOADED) g_last = std::string("map ") + (e->map && e->map->name ? e->map->name : "?");
    else if (e->type == HORIZON_EVENT_FINISH) g_last = "finish " + std::to_string(e->time_ms) + (e->engine_race ? " engine!" : "");
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_DrawMenu(void) {
    if (!g_imgui) return;
    ImGui::Text("last %s, panel draws %d", g_last.c_str(), g_panelDraws);
}

} // extern "C"

// One file of the plugin turns on the adapter.
#define HZOT_DRAW_MENU
#define HZOT_ON_EVENT
#define HZOT_EXTRA_CAPS OTMF_CAP_NETWORK
#define HORIZON_ON_OPENTMF_IMPLEMENTATION
#include "horizon_on_opentmf.h"

// test access for the fake host (same executable)
extern "C" const char* hzot_test_last() { return g_last.c_str(); }
extern "C" int32_t hzot_test_hook(const char* cmd, char*, int32_t) {
    const std::string c = cmd ? cmd : "";
    if (c == "queue") g_host->run_on_game_thread(g_host->plugin, &onQueued, nullptr);
    else if (c == "clear") g_last = "none";
    else if (c == "hotkey") onKey(nullptr);
    else return -1;
    return 0;
}

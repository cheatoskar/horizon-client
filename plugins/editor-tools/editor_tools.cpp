// Editor Tools (test version): fills or clears the area between two corners with the game's own functions.
// Meant to answer: does it work, is it one undo step, does the saved map load without the plugin?
// Only in the free map editor of TMNF (also TMLoader's exe for United), never online.
#define HORIZON_PLUGIN_BUILD
#include <stdarg.h>
#include <stdio.h>

#include "imgui.h"
#include "horizon_imgui.h"
#include "horizon_plugin.h"

#include "editor.h"

namespace {

const HorizonHostApi* g_host = nullptr;
bool g_imgui = false;
bool g_enabled = true;
bool g_supported = false;
bool g_broken = false; // the game's code raised an exception: nothing more until a restart
editor::Coord g_corner[2] = {};
bool g_set[2] = {};
int32_t g_keys[4] = {}; // Corner A, Corner B, Fill, Clear
char g_last[128] = "";

void* app() { return g_host->engine_pointer(HORIZON_ENGINE_APP); }

bool allowed() {
    return g_enabled && g_supported && !g_broken && g_host->get_game_state() == HORIZON_STATE_EDITOR && !g_host->is_online() &&
           g_host->actions_allowed(g_host->plugin) && !(g_host->host_flags() & HORIZON_HOST_FLAG_COMPETITION_PATCH);
}

void say(uint32_t kind, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last, sizeof(g_last), fmt, ap);
    va_end(ap);
    HorizonToast t = {};
    t.size = sizeof(t);
    t.kind = kind;
    t.title = g_last;
    t.duration_ms = 2500;
    g_host->notify(g_host->plugin, &t);
    g_host->log(g_host->plugin, HORIZON_LOG_INFO, "%s", g_last);
}

// All of these run on the game thread at the end of a frame (hotkey callback or run_on_game_thread).
void mark(int i) {
    if (!g_host || !allowed()) return;
    uint32_t dir = 0;
    const editor::Result r = editor::cursor(app(), &g_corner[i], &dir);
    if (r != editor::Result::Ok) return say(HORIZON_TOAST_WARN, "%s", editor::text(r));
    g_set[i] = true;
    say(HORIZON_TOAST_INFO, "Corner %c: %u, %u, %u", 'A' + i, g_corner[i].x, g_corner[i].y, g_corner[i].z);
}
void HORIZON_CALL onCornerA(void*) { mark(0); }
void HORIZON_CALL onCornerB(void*) { mark(1); }

void run(const char* what, editor::Result (*action)(void*, const editor::Box&, int*)) {
    if (!g_host || !allowed()) return;
    if (!g_set[0] || !g_set[1]) return say(HORIZON_TOAST_WARN, "Set both corners first");
    int n = 0;
    const editor::Result r = action(app(), editor::Box(g_corner[0], g_corner[1]), &n);
    if (r == editor::Result::Failed) g_broken = true;
    if (r == editor::Result::Ok) say(HORIZON_TOAST_OK, "%s: %d", what, n);
    else say(g_broken ? HORIZON_TOAST_ERROR : HORIZON_TOAST_WARN, "%s", editor::text(r));
}
void HORIZON_CALL onFill(void*) { run("Filled", editor::fill); }
void HORIZON_CALL onClear(void*) { run("Cleared", editor::clear); }

struct Action { const char* id; const char* name; const char* key; HorizonCallback run; };
// Ctrl+F6, Ctrl+F9 and Ctrl+F11 belong to TMVS and Horizon.
constexpr Action kActions[4] = {
    {"corner-a", "Corner A", "Ctrl+F7", onCornerA},
    {"corner-b", "Corner B", "Ctrl+F8", onCornerB},
    {"fill", "Fill", "Ctrl+F10", onFill},
    {"clear", "Clear", "Ctrl+F5", onClear},
};

} // namespace

extern "C" {

static const HorizonPluginInfo kInfo = {
    HORIZON_ABI, "editor-tools", "Editor Tools", "0.0.2", HORIZON_GAME_TMNF, HORIZON_CAP_MENU | HORIZON_CAP_GAME_EVENTS, HORIZON_FLAG_SOLO_ONLY | HORIZON_FLAG_LIVE_TOGGLE,
    "cheatoskar", "Test: fills and clears areas in the track editor.", HORIZON_ABI_MINOR,
};

HORIZON_EXPORT const HorizonPluginInfo* HORIZON_CALL HorizonPlugin_Info(void) { return &kInfo; }

HORIZON_EXPORT int32_t HORIZON_CALL HorizonPlugin_Init(const HorizonHostApi* host) {
    if (!host || host->abi != HORIZON_ABI) return 1;
    g_host = host;
    g_imgui = horizon_imgui_attach(host);
    const HorizonGameInfo* gi = host->game_info();
    g_supported = gi && editor::init(gi->exe_base, gi->exe_timestamp);
    host->log(host->plugin, HORIZON_LOG_INFO, "editor functions %s (exe timestamp %08x)", g_supported ? "found" : "not found",
              gi ? gi->exe_timestamp : 0u);
    for (int i = 0; i < 4; i++)
        g_keys[i] = host->register_hotkey(host->plugin, kActions[i].id, kActions[i].name, kActions[i].key, kActions[i].run, nullptr);
    host->subscribe(host->plugin, HORIZON_EVENT_BIT(HORIZON_EVENT_MAP_LOADED) | HORIZON_EVENT_BIT(HORIZON_EVENT_MENU_ENTERED));
    return 0;
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_Shutdown(void) { g_host = nullptr; }
HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_SetEnabled(int32_t enabled) { g_enabled = enabled != 0; }

// Another map: the corners belong to the old one.
HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_OnEvent(const HorizonEvent* e) {
    if (e && (e->type == HORIZON_EVENT_MAP_LOADED || e->type == HORIZON_EVENT_MENU_ENTERED)) g_set[0] = g_set[1] = false;
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_DrawMenu(void) {
    if (!g_imgui || !g_host) return;
    if (!g_supported) { ImGui::TextUnformatted(editor::text(editor::Result::WrongExe)); return; }
    if (g_broken) { ImGui::TextUnformatted("Stopped after an error. Restart the game."); return; }
    const bool ok = allowed();
    ImGui::BeginDisabled(!ok);
    for (int i = 0; i < 4; i++) {
        if (i % 2) ImGui::SameLine();
        char label[64];
        snprintf(label, sizeof(label), "%s (%s)", kActions[i].name, g_host->hotkey_text(g_host->plugin, g_keys[i]));
        if (ImGui::Button(label)) g_host->run_on_game_thread(g_host->plugin, kActions[i].run, nullptr);
    }
    ImGui::EndDisabled();
    for (int i = 0; i < 2; i++) {
        if (g_set[i]) ImGui::Text("Corner %c: %u, %u, %u", 'A' + i, g_corner[i].x, g_corner[i].y, g_corner[i].z);
        else ImGui::Text("Corner %c: not set", 'A' + i);
    }
    if (!ok) ImGui::TextUnformatted(editor::text(editor::Result::NotInEditor));
    if (g_last[0]) ImGui::TextUnformatted(g_last);
}

} // extern "C"

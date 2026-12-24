// Editor Tools (test version): places or removes a row of blocks at the editor's cursor with the game's own functions.
// Meant to answer: does it work, is it one undo step, does the saved map load without the plugin?
// Only in the free map editor of TMNF (also TMLoader's exe for United), never online.
#define HORIZON_PLUGIN_BUILD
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
int g_length = 1;
int32_t g_placeKey = 0, g_removeKey = 0;
char g_last[128] = "";

constexpr int kMaxLength = 16;

void* app() { return g_host->engine_pointer(HORIZON_ENGINE_APP); }

bool allowed() {
    return g_enabled && g_supported && !g_broken && g_host->get_game_state() == HORIZON_STATE_EDITOR && !g_host->is_online() &&
           g_host->actions_allowed(g_host->plugin) && !(g_host->host_flags() & HORIZON_HOST_FLAG_COMPETITION_PATCH);
}

void report(const char* what, editor::Result r, int done) {
    if (r == editor::Result::Failed) g_broken = true;
    if (r == editor::Result::Ok) snprintf(g_last, sizeof(g_last), "%s: %d", what, done);
    else snprintf(g_last, sizeof(g_last), "%s", editor::text(r));
    g_host->log(g_host->plugin, r == editor::Result::Failed ? HORIZON_LOG_ERROR : HORIZON_LOG_INFO, "%s: asked %d, done %d, %s", what,
                g_length, done, editor::text(r));
}

// Both run on the game thread at the end of a frame (hotkey callback or run_on_game_thread).
void HORIZON_CALL onPlace(void*) {
    if (!g_host || !allowed()) return;
    int n = 0;
    const editor::Result r = editor::place(app(), g_length, &n);
    report("Placed", r, n);
}

void HORIZON_CALL onRemove(void*) {
    if (!g_host || !allowed()) return;
    int n = 0;
    const editor::Result r = editor::remove(app(), g_length, &n);
    report("Removed", r, n);
}

} // namespace

extern "C" {

static const HorizonPluginInfo kInfo = {
    HORIZON_ABI, "editor-tools", "Editor Tools", "0.0.1", HORIZON_GAME_TMNF, HORIZON_CAP_MENU, HORIZON_FLAG_SOLO_ONLY | HORIZON_FLAG_LIVE_TOGGLE,
    "cheatoskar", "Test: places and removes rows of blocks in the track editor.", HORIZON_ABI_MINOR,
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
    g_length = host->get_int(host->plugin, "Length", 1);
    if (g_length < 1 || g_length > kMaxLength) g_length = 1;
    g_placeKey = host->register_hotkey(host->plugin, "place", "Place", "Ctrl+F9", onPlace, nullptr);
    g_removeKey = host->register_hotkey(host->plugin, "remove", "Remove", "Ctrl+F10", onRemove, nullptr);
    return 0;
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_Shutdown(void) { g_host = nullptr; }
HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_SetEnabled(int32_t enabled) { g_enabled = enabled != 0; }

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_DrawMenu(void) {
    if (!g_imgui || !g_host) return;
    if (!g_supported) { ImGui::TextUnformatted(editor::text(editor::Result::WrongExe)); return; }
    if (g_broken) { ImGui::TextUnformatted("Stopped after an error. Restart the game."); return; }
    if (ImGui::SliderInt("Length", &g_length, 1, kMaxLength, "%d", ImGuiSliderFlags_AlwaysClamp)) g_host->set_int(g_host->plugin, "Length", g_length);
    const bool ok = allowed();
    ImGui::BeginDisabled(!ok);
    if (ImGui::Button("Place")) g_host->run_on_game_thread(g_host->plugin, onPlace, nullptr);
    ImGui::SameLine();
    if (ImGui::Button("Remove")) g_host->run_on_game_thread(g_host->plugin, onRemove, nullptr);
    ImGui::EndDisabled();
    ImGui::Text("Keys: %s, %s", g_host->hotkey_text(g_host->plugin, g_placeKey), g_host->hotkey_text(g_host->plugin, g_removeKey));
    editor::Coord c = {};
    uint32_t dir = 0;
    const editor::Result r = ok ? editor::cursor(app(), &c, &dir) : editor::Result::NotInEditor;
    if (r == editor::Result::Ok) ImGui::Text("Cursor: %u, %u, %u (direction %u)", c.x, c.y, c.z, dir);
    else ImGui::TextUnformatted(editor::text(r));
    if (g_last[0]) ImGui::TextUnformatted(g_last);
}

} // extern "C"

// Editor Tools (test version): select, fill, copy and move blocks in the map editor of TMNF and TMUF, never online.
// The tools are a sheet at the left edge of the editor (sheet.cpp), as in my OpenTMF.
#define HORIZON_PLUGIN_BUILD
#include <algorithm>
#include <string>
#include <vector>

#include "imgui.h"
#include "horizon_imgui.h"
#include "horizon_plugin.h"

#include "editor.h"
#include "sheet.h"
#include "tools.h"

namespace {

const HorizonHostApi* g_host = nullptr;
bool g_imgui = false;
bool g_enabled = true;
bool g_supported = false;

int32_t g_keys[sheet::kKeyCount] = {};
bool g_clicks = false; // the left mouse button marks or pastes

void* app() { return g_host->engine_pointer(HORIZON_ENGINE_APP); }

bool allowed() {
    return g_enabled && g_supported && g_host->get_game_state() == HORIZON_STATE_EDITOR && !g_host->is_online() &&
           g_host->actions_allowed(g_host->plugin) && !(g_host->host_flags() & HORIZON_HOST_FLAG_COMPETITION_PATCH);
}

// Every fault once in the log, wherever it came from. A player whose tools stopped gets told what helps.
void reportFault() {
    static std::string logged;
    static bool told = false;
    const std::string fault = editor::lastFault();
    if (fault != logged) g_host->log(g_host->plugin, HORIZON_LOG_WARN, "%s, renderer %s", fault.c_str(), editor::rendererFound() ? "found" : "not found");
    logged = fault;
    const bool broken = tools::state().broken;
    if (broken && !told) {
        HorizonToast t = {};
        t.size = sizeof(t);
        t.kind = HORIZON_TOAST_WARN;
        t.title = "Editor Tools stopped. Go to the main menu and open the map again.";
        t.duration_ms = 6000;
        g_host->notify(g_host->plugin, &t);
    }
    told = broken;
}

// Game thread, at the end of a frame. Hotkeys answer with a toast, the window with its log.
void execute(const std::string& line, bool toast) {
    if (!g_host || !allowed()) return;
    if (line.rfind("mode", 0) == 0) { // "mode": the next one, "mode 0": this one
        const int now = line.size() > 5 ? line[5] - '0' : int(tools::state().occupied) + 1;
        tools::state().occupied = tools::Occupied(now % 3);
        if (tools::state().mouse == tools::Mouse::Paste) tools::showSelection(app(), true); // other blocks fit now
        return;
    }
    if (line == "frame") { tools::showSelection(app(), true); return; }
    using tools::Mouse;
    const Mouse mouse = tools::state().mouse;
    if (line == "mark") {
        sheet::unfold(); // it says what to click
        const tools::Info i = tools::info(app());
        const char* why = i.ready ? nullptr : editor::text(i.open ? editor::Result::Busy : editor::Result::NotInEditor);
        tools::mouse(app(), mouse == Mouse::First || mouse == Mouse::Second ? Mouse::Editor : Mouse::First);
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, "mark -> %s%s%s", tools::state().mouse == Mouse::First ? "click two corners" : "off", why ? ", but: " : "", why ? why : "");
        if (why) sheet::note(false, why);
        return;
    }
    // the button hangs the copy at the cursor and takes it off again, the key sets it the second time
    if (line == "hang" || (line == "hang-key" && mouse != Mouse::Paste)) { tools::mouse(app(), mouse == Mouse::Paste ? Mouse::Editor : Mouse::Paste); return; }
    const tools::Reply r = line == "hang-key" || line == "down" ? tools::click(app(), true) : line == "up" ? tools::click(app(), false) : tools::command(app(), line);
    if (r.text.empty()) return;
    sheet::note(r.ok, r.text);
    std::string oneLine = r.text.substr(0, 300);
    std::replace(oneLine.begin(), oneLine.end(), '\n', ' ');
    g_host->log(g_host->plugin, HORIZON_LOG_INFO, "%s -> %s%s", line.c_str(), oneLine.c_str(), editor::rendererFound() ? "" : " (renderer not found)");
    if (!toast) return;
    HorizonToast t = {};
    t.size = sizeof(t);
    t.kind = r.ok ? HORIZON_TOAST_OK : HORIZON_TOAST_WARN;
    t.title = r.text.c_str();
    t.duration_ms = 2000;
    g_host->notify(g_host->plugin, &t);
}

void HORIZON_CALL onKey(void* user) { execute(static_cast<const char*>(user), true); }
void HORIZON_CALL onQueued(void* user) {
    std::string* line = static_cast<std::string*>(user);
    execute(*line, false);
    delete line;
}
void queue(const std::string& line) {
    g_host->run_on_game_thread(g_host->plugin, onQueued, new std::string(line));
}

void HORIZON_CALL onLine(void*) { if (g_host && allowed()) sheet::typeCommand(); }
void HORIZON_CALL onShow(void*) { if (g_host && allowed()) {
        const bool open = sheet::toggle();
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, "tools %s with the key", open ? "opened" : "folded");
    }
}

struct Key { const char* id; const char* name; const char* key; const char* command; };
// In the order of sheet::KeyId. Ctrl+F6, Ctrl+F9 and Ctrl+F11 belong to TMVS and Horizon.
constexpr Key kKeys[sheet::kKeyCount] = {
    {"corner-a", "Position 1", "Ctrl+F7", "pos1"}, {"corner-b", "Position 2", "Ctrl+F8", "pos2"},
    {"fill", "Fill", "Ctrl+F", "fill"},            {"clear", "Clear", "Ctrl+Del", "clear"},
    {"undo", "Undo", "Ctrl+Z", "undo"},            {"redo", "Redo", "Ctrl+Y", "redo"},
    {"cut", "Cut", "Ctrl+X", "cut"},               {"copy", "Copy", "Ctrl+C", "copy"},
    {"paste", "Paste", "Ctrl+V", "hang-key"},
    {"mark", "Mark", "Ctrl+B", "mark"},            {"line", "Command line", "Ctrl+T", nullptr},
    {"show", "Show tools", "Ctrl+E", nullptr},
};

void drawSheet() {
    const tools::Info i = tools::info(app());
    if (!i.open) return;
    const tools::State& st = tools::state();
    const HorizonStyle* style = g_host->style();
    sheet::View v = {};
    v.ready = i.ready;
    for (int k = 0; k < 2; k++) {
        v.set[k] = st.set[k];
        v.pos[k] = std::to_string(st.pos[k].x) + "," + std::to_string(st.pos[k].y) + "," + std::to_string(st.pos[k].z);
    }
    v.area = i.area;
    v.hasBlocks = i.blocks > 0;
    v.block = i.block;
    v.blockFits = i.blockFits;
    v.copied = i.copied;
    v.last = i.last;
    v.occupied = int(st.occupied);
    // copied: the host answers every call in the same buffer
    static std::string keys[sheet::kKeyCount];
    for (int k = 0; k < sheet::kKeyCount; k++) {
        const char* t = g_host->hotkey_text(g_host->plugin, g_keys[k]);
        keys[k] = t ? t : "";
        v.keys[k] = keys[k].c_str();
    }
    v.names = &tools::knownNames();
    v.actions = &tools::commandList();
    v.mouse = i.ready ? int(st.mouse) : 0;
    v.fit = i.fit; v.replace = i.replace; v.out = i.out;
    if (i.moved) queue("frame");
    v.text = style && style->font_body ? static_cast<ImFont*>(style->font_body) : ImGui::GetFont();
    v.small = HORIZON_STYLE_HAS(style, font_small) && style->font_small ? static_cast<ImFont*>(style->font_small) : v.text;
    v.scale = style && style->scale > 0 ? style->scale : 1.0f;
    std::vector<std::string> commands;
    sheet::draw(v, &commands);
    for (const std::string& c : commands) queue(c);
    // the map's clicks: the host keeps them from the game meanwhile
    g_clicks = v.mouse != 0;
    if (!g_clicks) return;
    if (ImGui::IsMouseClicked(0) && !ImGui::GetIO().WantCaptureMouse) queue("down");
    else if (ImGui::IsMouseReleased(0)) queue("up");
}

} // namespace

extern "C" {

static const HorizonPluginInfo kInfo = {
    HORIZON_ABI, "editor-tools", "Editor Tools", "0.5.8", HORIZON_GAME_FOREVER | HORIZON_GAME_ESWC | HORIZON_GAME_SUNRISE | HORIZON_GAME_ORIGINAL, HORIZON_CAP_MENU | HORIZON_CAP_OVERLAY | HORIZON_CAP_GAME_EVENTS, HORIZON_FLAG_SOLO_ONLY | HORIZON_FLAG_LIVE_TOGGLE,
    "cheatoskar", "Mark, copy, move, mirror and fill blocks in the track editor.", HORIZON_ABI_MINOR,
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
    for (int i = 0; i < sheet::kKeyCount; i++)
        g_keys[i] = host->register_hotkey(host->plugin, kKeys[i].id, kKeys[i].name, kKeys[i].key,
                                          i == sheet::kLine ? onLine : i == sheet::kShow ? onShow : onKey, const_cast<char*>(kKeys[i].command));
    host->subscribe(host->plugin, HORIZON_EVENT_BIT(HORIZON_EVENT_MENU_ENTERED) | HORIZON_EVENT_BIT(HORIZON_EVENT_GAME_STATE));
    return 0;
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_Shutdown(void) { g_host = nullptr; }

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_SetEnabled(int32_t enabled) {
    if (!enabled && g_host && allowed()) tools::showSelection(app(), false);
    g_enabled = enabled != 0;
}

// Not at MAP_LOADED: the game's undo loads the map again. Positions outside a smaller map are dropped when used.
HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_OnEvent(const HorizonEvent* e) {
    if (!e || !g_host) return;
    if (e->type == HORIZON_EVENT_MENU_ENTERED) { tools::newMap(); sheet::unfold(); }
    // no frame while the map is driven
    if (e->type == HORIZON_EVENT_GAME_STATE && g_supported) tools::showSelection(app(), g_host->get_game_state() == HORIZON_STATE_EDITOR);
}

// The sheet at the left edge, only while the map editor is open. The host keeps its clicks and typing from the game
// (HORIZON_HOST_FLAG_INPUT).
HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_DrawOverlay(void) {
    if (!g_imgui || !g_host) return;
    reportFault();
    const bool show = allowed() && !tools::state().broken && !g_host->menu_open();
    static bool flagged = false;
    if (show != flagged) g_host->set_host_flag(g_host->plugin, HORIZON_HOST_FLAG_INPUT, show);
    flagged = show;
    static bool clicks = false;
    if (show) drawSheet();
    if (!show) g_clicks = false;
    if (g_clicks != clicks) g_host->set_host_flag(g_host->plugin, HORIZON_HOST_FLAG_CLICKS, g_clicks);
    clicks = g_clicks;
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_DrawMenu(void) {
    if (!g_imgui || !g_host) return;
    if (!g_supported) { ImGui::TextUnformatted(editor::text(editor::Result::WrongExe)); return; }
    if (tools::state().broken) { ImGui::TextUnformatted("Stopped after an error. Go to the main menu and open the map again."); return; }
    ImGui::TextUnformatted("The tools are at the left edge of the track editor.");
    ImGui::Spacing();
    if (!ImGui::BeginTable("##keys", 2, ImGuiTableFlags_SizingFixedFit)) return;
    for (int i = 0; i < sheet::kKeyCount; i++) {
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(kKeys[i].name);
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", g_host->hotkey_text(g_host->plugin, g_keys[i]));
    }
    ImGui::EndTable();
}

} // extern "C"

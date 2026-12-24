// Editor Tools (test version): select, fill, copy and move blocks in the map editor of TMNF and TMUF, never online.
// The window is the plugin's page: a click on the plugin in Horizon's top bar opens it over the editor.
#define HORIZON_PLUGIN_BUILD
#include <stdio.h>
#include <string.h>

#include <deque>

#include "imgui.h"
#include "horizon_imgui.h"
#include "horizon_plugin.h"

#include "tools.h"

namespace {

const HorizonHostApi* g_host = nullptr;
bool g_imgui = false;
bool g_enabled = true;
bool g_supported = false;

struct Line { bool ok; std::string text; };
std::deque<Line> g_log;
std::vector<std::string> g_history;
int g_historyAt = -1;
bool g_scroll = false, g_focus = false;
char g_input[256] = "";
char g_block[128] = "hand";
int g_steps = 1;
bool g_moveBlocks = true;
int32_t g_keys[9] = {};

void* app() { return g_host->engine_pointer(HORIZON_ENGINE_APP); }

bool allowed() {
    return g_enabled && g_supported && g_host->get_game_state() == HORIZON_STATE_EDITOR && !g_host->is_online() &&
           g_host->actions_allowed(g_host->plugin) && !(g_host->host_flags() & HORIZON_HOST_FLAG_COMPETITION_PATCH);
}

void note(bool ok, const std::string& text) {
    size_t at = 0;
    while (at <= text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        g_log.push_back({ok, text.substr(at, end - at)});
        at = end + 1;
    }
    while (g_log.size() > 200) g_log.pop_front();
    g_scroll = true;
}

// Game thread, at the end of a frame. Hotkeys answer with a toast, the window with its log.
void execute(const std::string& line, bool toast) {
    if (!g_host || !allowed()) return;
    const tools::Reply r = tools::command(app(), line);
    if (r.text.empty()) return;
    note(r.ok, r.text);
    g_host->log(g_host->plugin, HORIZON_LOG_INFO, "%s -> %s", line.c_str(), r.text.substr(0, r.text.find('\n')).c_str());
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

struct Key { const char* id; const char* name; const char* key; const char* command; };
// Ctrl+F6, Ctrl+F9 and Ctrl+F11 belong to TMVS and Horizon.
constexpr Key kKeys[9] = {
    {"corner-a", "Position 1", "Ctrl+F7", "pos1"}, {"corner-b", "Position 2", "Ctrl+F8", "pos2"},
    {"fill", "Fill", "Ctrl+F10", "fill"},          {"clear", "Clear", "Ctrl+F5", "clear"},
    {"undo", "Undo", "Ctrl+Z", "undo"},            {"redo", "Redo", "Ctrl+Y", "redo"},
    {"cut", "Cut", "Ctrl+X", "cut"},               {"copy", "Copy", "Ctrl+C", "copy"},
    {"paste", "Paste", "Ctrl+V", "paste"},
};

// Up and down: earlier commands. Tab: the block name being typed.
int onEdit(ImGuiInputTextCallbackData* d) {
    if (d->EventFlag == ImGuiInputTextFlags_CallbackHistory) {
        const int n = int(g_history.size());
        if (!n) return 0;
        if (d->EventKey == ImGuiKey_UpArrow) g_historyAt = g_historyAt < 0 ? n - 1 : g_historyAt > 0 ? g_historyAt - 1 : 0;
        else if (g_historyAt >= 0 && ++g_historyAt >= n) g_historyAt = -1;
        d->DeleteChars(0, d->BufTextLen);
        if (g_historyAt >= 0) d->InsertChars(0, g_history[size_t(g_historyAt)].c_str());
    } else if (d->EventFlag == ImGuiInputTextFlags_CallbackCompletion) {
        int from = d->CursorPos;
        while (from > 0 && !strchr(" ,%", d->Buf[from - 1])) from--;
        const std::string word(d->Buf + from, d->Buf + d->CursorPos);
        if (word.empty() || word[0] == '/') return 0;
        std::vector<std::string> hits;
        for (const std::string& n : tools::knownNames())
            if (editor::contains(n, word)) hits.push_back(n);
        if (hits.size() == 1) {
            d->DeleteChars(from, d->CursorPos - from);
            d->InsertChars(d->CursorPos, hits[0].c_str());
        } else if (!hits.empty()) {
            std::string t;
            for (size_t i = 0; i < hits.size() && i < 12; i++) t += (i ? "\n" : "") + hits[i];
            if (hits.size() > 12) t += "\n...";
            note(true, t);
        }
    }
    return 0;
}

void tip(const char* text) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", text);
}

void drawPositions(float unit) {
    tools::State& st = tools::state();
    for (int i = 0; i < 2; i++) {
        ImGui::PushID(i);
        const std::string name = i ? "pos2" : "pos1";
        if (ImGui::Button(i ? "Pos 2" : "Pos 1", ImVec2(unit * 5, 0))) queue(name);
        char t[96];
        snprintf(t, sizeof(t), "Takes the editor's cursor (%s).", g_host->hotkey_text(g_host->plugin, g_keys[i]));
        tip(t);
        ImGui::SameLine();
        int v[3] = {int(st.pos[i].x), int(st.pos[i].y), int(st.pos[i].z)};
        ImGui::SetNextItemWidth(unit * 12);
        ImGui::InputInt3("##at", v);
        if (ImGui::IsItemDeactivatedAfterEdit() && v[0] >= 0 && v[1] >= 0 && v[2] >= 0)
            queue(name + " " + std::to_string(v[0]) + "," + std::to_string(v[1]) + "," + std::to_string(v[2]));
        tip("x, height, z");
        if (!st.set[i]) { ImGui::SameLine(); ImGui::TextDisabled("not set"); }
        ImGui::PopID();
    }
}

void button(const char* label, const std::string& command, const char* hint, bool sameLine = true) {
    if (sameLine) ImGui::SameLine();
    if (ImGui::Button(label)) queue(command);
    if (hint) tip(hint);
}

void drawWindow() {
    const float unit = ImGui::GetFontSize();
    const std::string block = g_block[0] ? g_block : "hand";
    drawPositions(unit);
    ImGui::Separator();

    ImGui::SetNextItemWidth(unit * 14);
    ImGui::InputText("Block", g_block, sizeof(g_block));
    tip("hand = the block chosen in the editor. Or a mix: 70%RoadMain,30%air");
    ImGui::SetNextItemWidth(unit * 14);
    int mode = int(tools::state().occupied);
    if (ImGui::Combo("Occupied", &mode, "Keep\0Replace\0Overlap\0")) tools::state().occupied = tools::Occupied(mode);
    tip("What happens to blocks in the way. Overlap puts blocks into each other.");
    button("Fill", "set " + block, "Fills the selection.", false);
    button("Walls", "walls " + block, nullptr);
    button("Shell", "outline " + block, nullptr);
    button("Swap", "replace " + block, "Turns every selected block into this one.");
    button("Clear", "clear", "Removes the selected blocks.");
    ImGui::Separator();

    button("Copy", "copy", nullptr, false);
    button("Cut", "cut", nullptr);
    button("Paste", "paste", "At the editor's cursor.");
    button("Rotate", "rotate 90", "Turns the copy by 90 degrees.");
    button("Undo", "undo", nullptr);
    button("Redo", "redo", nullptr);
    ImGui::Separator();

    if (ImGui::RadioButton("Blocks", g_moveBlocks)) g_moveBlocks = true;
    ImGui::SameLine();
    if (ImGui::RadioButton("Selection", !g_moveBlocks)) g_moveBlocks = false;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(unit * 6);
    if (ImGui::InputInt("Steps", &g_steps)) g_steps = g_steps < 1 ? 1 : g_steps > 32 ? 32 : g_steps;
    static const char* const kDirections[6] = {"North", "East", "South", "West", "Up", "Down"};
    for (int i = 0; i < 6; i++) button(kDirections[i], (g_moveBlocks ? "move " : "shift ") + std::to_string(g_steps) + " " + kDirections[i], nullptr, i > 0);
    ImGui::Separator();

    const float line = ImGui::GetFrameHeightWithSpacing();
    const float room = ImGui::GetContentRegionAvail().y - line;
    ImGui::BeginChild("##log", ImVec2(0, room > unit * 6 ? room : unit * 6), ImGuiChildFlags_Borders);
    for (const Line& l : g_log) {
        if (!l.ok) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.55f, 0.4f, 1.0f));
        ImGui::TextWrapped("%s", l.text.c_str());
        if (!l.ok) ImGui::PopStyleColor();
    }
    if (g_scroll) ImGui::SetScrollHereY(1.0f);
    g_scroll = false;
    ImGui::EndChild();
    if (g_focus) ImGui::SetKeyboardFocusHere();
    g_focus = false;
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##command", "//set 70%RoadMain,30%air   //help", g_input, sizeof(g_input),
                                 ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory | ImGuiInputTextFlags_CallbackCompletion, onEdit)) {
        if (g_input[0]) {
            note(true, std::string("> ") + g_input);
            if (g_history.empty() || g_history.back() != g_input) g_history.push_back(g_input);
            queue(g_input);
        }
        g_historyAt = -1;
        g_input[0] = 0;
        g_focus = true; // stays in the line for the next command
    }
}

} // namespace

extern "C" {

static const HorizonPluginInfo kInfo = {
    HORIZON_ABI, "editor-tools", "Editor Tools", "0.1.0", HORIZON_GAME_FOREVER, HORIZON_CAP_MENU | HORIZON_CAP_GAME_EVENTS, HORIZON_FLAG_SOLO_ONLY | HORIZON_FLAG_LIVE_TOGGLE,
    "cheatoskar", "Test: select, fill, copy and move blocks in the track editor.", HORIZON_ABI_MINOR,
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
    for (int i = 0; i < 9; i++)
        g_keys[i] = host->register_hotkey(host->plugin, kKeys[i].id, kKeys[i].name, kKeys[i].key, onKey, const_cast<char*>(kKeys[i].command));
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
    if (e->type == HORIZON_EVENT_MENU_ENTERED) tools::newMap();
    // no frame while the map is driven
    if (e->type == HORIZON_EVENT_GAME_STATE && g_supported) tools::showSelection(app(), g_host->get_game_state() == HORIZON_STATE_EDITOR);
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_DrawMenu(void) {
    if (!g_imgui || !g_host) return;
    if (!g_supported) { ImGui::TextUnformatted(editor::text(editor::Result::WrongExe)); return; }
    if (tools::state().broken) { ImGui::TextUnformatted("Stopped after an error. Restart the game."); return; }
    const bool ok = allowed();
    if (!ok) ImGui::TextUnformatted(editor::text(editor::Result::NotInEditor));
    ImGui::BeginDisabled(!ok);
    drawWindow();
    ImGui::EndDisabled();
}

} // extern "C"

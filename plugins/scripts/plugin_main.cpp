// Horizon Scripts: the AngelScript script engine as a Horizon plugin.
//
// Scripts live in <game>\horizon\scripts\<id>\ (info.toml + *.as) and run on every supported game with
// the same API (src/api_*.cpp, docs/scripting.md). This file holds the plugin exports and the "Scripts"
// tab: the list with on/off, reload, folders, permissions, errors with file:line, the settings page
// built from [Setting] globals and each script's own RenderMenu() page. The plugin's page in the menu
// is two panels (ABI 1.2): "Scripts" first, then "Options"; there is no DrawMenu export.
// Script widgets (UI::AddWidget + RenderWidget) become host panels (HUD, off until shown): the layout mode
// moves, resizes and minimises them like any module's widget and the host saves their place per widget.
#define HORIZON_PLUGIN_BUILD
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "imgui.h"
#include "horizon_imgui.h"
#include "horizon_plugin.h"

#include "angelscript.h"
#include "engine.h"
#include "fsutil.h"
#include "platform.h"
#ifdef HZ_OPENTMF
#include "horizon_on_opentmf.h" // hzot::host(): OpenTMF's scripts folder
#endif

namespace {

using namespace hs;

const HorizonHostApi* g_host = nullptr;
bool g_imgui = false;
bool g_panels = false;
bool g_enabled = true;
Manager g_mgr;
std::string g_selected;
bool g_cp = false;
uint64_t g_cpCheckAt = 0;
uint64_t g_lastFrameUs = 0;
std::string g_initError;

// ---------------------------------------------------------------- style helpers ------------------
const HorizonStyle* style() { return g_host && g_host->style ? g_host->style() : nullptr; }
ImVec4 tok(HorizonColor HorizonStyle::*c, ImVec4 fallback) {
    const HorizonStyle* s = style();
    return (s && s->size >= sizeof(HorizonStyle)) ? horizon_color(s->*c) : fallback;
}
ImVec4 accent() { return tok(&HorizonStyle::accent, ImVec4(1.0f, 0.42f, 0.10f, 1.0f)); }
ImVec4 muted() { return tok(&HorizonStyle::muted, ImVec4(0.56f, 0.59f, 0.64f, 1.0f)); }
ImVec4 text2() { return tok(&HorizonStyle::text2, ImVec4(0.77f, 0.79f, 0.82f, 1.0f)); }
ImVec4 okc() { return tok(&HorizonStyle::ok, ImVec4(0.24f, 0.86f, 0.52f, 1.0f)); }
ImVec4 warn() { return tok(&HorizonStyle::warn, ImVec4(0.95f, 0.76f, 0.31f, 1.0f)); }
ImVec4 bad() { return tok(&HorizonStyle::bad, ImVec4(1.0f, 0.36f, 0.36f, 1.0f)); }
// the theme's corners, rows and chips (ABI 1.8, Stadium square); fallbacks: the look of older hosts
bool themed() {
    const HorizonStyle* s = g_host && g_host->style ? g_host->style() : nullptr;
    return HORIZON_STYLE_HAS(s, theme);
}
float themeRadius(float fallback) { return themed() ? g_host->style()->radius_sm : fallback; }
float pillRadius(float h) { return themed() ? std::min(g_host->style()->radius_pill, h * 0.5f) : h * 0.5f; }
ImVec4 rowColour(bool selected, float fallbackAlpha) {
    if (themed()) {
        const HorizonColor c = selected ? g_host->style()->row_selected : g_host->style()->row;
        if (c.a > 0.0f) return horizon_color(c);
    }
    return ImVec4(1.0f, 1.0f, 1.0f, fallbackAlpha);
}
float uiScale() {
    const HorizonStyle* s = style();
    return (s && s->scale > 0.0f) ? s->scale : 1.0f;
}
ImFont* font(void* HorizonStyle::*f) {
    const HorizonStyle* s = style();
    return s && s->size >= sizeof(HorizonStyle) ? static_cast<ImFont*>(s->*f) : nullptr;
}

void mutedText(const std::string& t) {
    ImGui::PushStyleColor(ImGuiCol_Text, muted());
    ImGui::TextUnformatted(t.c_str());
    ImGui::PopStyleColor();
}

void wrapped(const std::string& t, ImVec4 c) {
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(t.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

ImVec4 stateColor(ScriptState s) {
    switch (s) {
    case ScriptState::Running: return okc();
    case ScriptState::Paused:
    case ScriptState::BlockedCp: return warn();
    case ScriptState::Failed:
    case ScriptState::Stopped:
    case ScriptState::Suspended: return bad();
    default: return muted();
    }
}

// SameLine() when an item w pixels wide still fits after the last item, else the next item starts a new line
// (buttons and chips wrap instead of being cut off in a narrow menu).
void sameLineIfFits(float w) {
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + w <= right) ImGui::SameLine();
}
float buttonWidth(const char* label) { return ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f; }

ImVec2 chipSize(const char* label) {
    const float s = uiScale();
    const ImVec2 ts = ImGui::CalcTextSize(label);
    return ImVec2(ts.x + 16.0f * s, ts.y + 6.0f * s);
}
// A small neutral tag (permissions, online, games): grey like the rest of the menu; c only tints the text.
void chip(const char* label, ImVec4 c) {
    const float s = uiScale();
    const ImVec2 pad(8.0f * s, 3.0f * s);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 size = chipSize(label);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, 0.07f)), pillRadius(size.y));
    dl->AddText(ImVec2(p.x + pad.x, p.y + pad.y), ImGui::ColorConvertFloat4ToU32(c), label);
    ImGui::Dummy(size);
}

// Fingers instead of a mouse (OpenTMF on a phone).
bool touchUi() {
#ifdef HZ_OPENTMF
    return hzot::touch();
#else
    return false;
#endif
}
bool smallButton(const char* label) { return touchUi() ? ImGui::Button(label) : ImGui::SmallButton(label); }

void dot(ImVec4 c) {
    const float s = uiScale();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetTextLineHeight();
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + 5.0f * s, p.y + h * 0.5f), 4.0f * s, ImGui::ColorConvertFloat4ToU32(c));
    ImGui::Dummy(ImVec2(12.0f * s, h));
}

// Explorer on Windows. Linux and Android have no "open this folder" the plugin could call: no buttons there.
#ifdef _WIN32
const bool kCanOpenFolders = true;
void openFolder(const std::wstring& path) {
    makeDirs(path);
    ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
#else
const bool kCanOpenFolders = false;
void openFolder(const std::wstring& path) { makeDirs(path); }
#endif

// ---------------------------------------------------------------- state ---------------------------
void checkCompetitionPatch() {
    const uint64_t now = tickMs();
    if (now < g_cpCheckAt) return;
    g_cpCheckAt = now + 1000;
#ifdef _WIN32
    g_cp = (g_host->game_info()->game & HORIZON_GAME_FOREVER) && GetModuleHandleW(L"TMCompPatch.dll") != nullptr;
#else
    g_cp = false; // the Competition Patch exists only for TmForever on Windows
#endif
}

void updateGate() {
    checkCompetitionPatch();
    GateInput in;
    in.game = g_mgr.game;
    in.online = g_host->is_online() != 0;
    in.cpLoaded = g_cp;
    in.hostAllows = g_host->actions_allowed(g_host->plugin) != 0;
    g_mgr.setGateInput(in);
}

void loadConfig() {
    g_mgr.cfg.callLimitMs = std::clamp(g_host->get_int(g_host->plugin, "CallLimitMs", 25), 5, 200);
    g_mgr.cfg.readLimit = std::clamp(g_host->get_int(g_host->plugin, "ReadLimit", 4000), 500, 20000);
    g_mgr.cfg.hideInCaptures = g_host->get_int(g_host->plugin, "HideInCaptures", 1) != 0;
}

// ---------------------------------------------------------------- settings page ------------------
void drawSettingWidget(Script& s, ScriptSetting& st) {
    const std::string label = (st.meta.name.empty() ? st.var : st.meta.name) + "##" + st.var;
    bool changed = false;
    const int stringType = g_mgr.stringTypeId();
    const SettingMeta& m = st.meta;
    const bool range = m.hasMin && m.hasMax;
    switch (st.typeId) {
    case asTYPEID_BOOL: changed = ImGui::Checkbox(label.c_str(), static_cast<bool*>(st.addr)); break;
    case asTYPEID_INT32: {
        int* v = static_cast<int*>(st.addr);
        if (!m.options.empty()) {
            std::vector<const char*> items;
            for (const std::string& o : m.options) items.push_back(o.c_str());
            changed = ImGui::Combo(label.c_str(), v, items.data(), static_cast<int>(items.size()));
        } else if (range) {
            changed = ImGui::SliderInt(label.c_str(), v, static_cast<int>(m.min), static_cast<int>(m.max));
        } else {
            changed = ImGui::InputInt(label.c_str(), v);
        }
        break;
    }
    case asTYPEID_UINT32: {
        uint32_t* v = static_cast<uint32_t*>(st.addr);
        if (range) {
            const uint32_t lo = static_cast<uint32_t>(m.min), hi = static_cast<uint32_t>(m.max);
            changed = ImGui::SliderScalar(label.c_str(), ImGuiDataType_U32, v, &lo, &hi);
        } else {
            changed = ImGui::InputScalar(label.c_str(), ImGuiDataType_U32, v);
        }
        break;
    }
    case asTYPEID_FLOAT: {
        float* v = static_cast<float*>(st.addr);
        changed = range ? ImGui::SliderFloat(label.c_str(), v, static_cast<float>(m.min), static_cast<float>(m.max), "%.2f")
                        : ImGui::InputFloat(label.c_str(), v, 0.0f, 0.0f, "%.3f");
        break;
    }
    case asTYPEID_DOUBLE: {
        double* v = static_cast<double*>(st.addr);
        changed = range ? ImGui::SliderScalar(label.c_str(), ImGuiDataType_Double, v, &m.min, &m.max, "%.3f")
                        : ImGui::InputDouble(label.c_str(), v, 0.0, 0.0, "%.4f");
        break;
    }
    default:
        if (st.typeId == stringType) {
            std::string* v = static_cast<std::string*>(st.addr);
            char buf[4096]; // like the host settings read
            copyCut(buf, sizeof(buf), v->c_str());
            changed = m.multiline ? ImGui::InputTextMultiline(label.c_str(), buf, sizeof(buf), ImVec2(0, 80.0f * uiScale()))
                                  : ImGui::InputText(label.c_str(), buf, sizeof(buf));
            if (changed) *v = buf;
        }
        break;
    }
    if (!m.description.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", m.description.c_str());
    if (changed) g_mgr.settingChanged(s, st);
}

void drawSettings(Script& s) {
    int shown = 0;
    // the field and its label both fit: the field gets what is left after the longest label, at most 260 px
    float labelW = 0.0f;
    for (const ScriptSetting& st : s.settings)
        if (!st.meta.hidden) labelW = std::max(labelW, ImGui::CalcTextSize((st.meta.name.empty() ? st.var : st.meta.name).c_str()).x);
    const float room = ImGui::GetContentRegionAvail().x - labelW - ImGui::GetStyle().ItemInnerSpacing.x - 4.0f * uiScale();
    ImGui::PushItemWidth(std::max(90.0f * uiScale(), std::min(260.0f * uiScale(), room)));
    for (ScriptSetting& st : s.settings) {
        if (st.meta.hidden) continue;
        drawSettingWidget(s, st);
        shown++;
    }
    ImGui::PopItemWidth();
    if (shown && smallButton("Reset to defaults")) g_mgr.resetSettings(s);
}

// ---------------------------------------------------------------- scripts tab ---------------------
void drawMessages(Script& s, bool problems) {
    ImFont* mono = font(&HorizonStyle::font_mono);
    int n = 0;
    for (const Message& m : s.messages) {
        const bool problem = m.kind == Message::Error || m.kind == Message::Warning;
        if (problem != problems) continue;
        n++;
    }
    if (!n) {
        mutedText(problems ? "No errors." : "Nothing logged yet.");
        return;
    }
    const float lineH = ImGui::GetTextLineHeightWithSpacing();
    const float pad = ImGui::GetStyle().WindowPadding.y * 2.0f;
    const float h = std::min(static_cast<float>(n) * lineH * 1.5f + pad + 4.0f * uiScale(), problems ? 220.0f * uiScale() : 160.0f * uiScale());
    ImGui::PushStyleColor(ImGuiCol_ChildBg, tok(&HorizonStyle::bg2, ImVec4(0.06f, 0.07f, 0.10f, 1.0f)));
    if (ImGui::BeginChild(problems ? "##problems" : "##log", ImVec2(0, h), ImGuiChildFlags_AlwaysUseWindowPadding)) {
        for (const Message& m : s.messages) {
            const bool problem = m.kind == Message::Error || m.kind == Message::Warning;
            if (problem != problems) continue;
            const ImVec4 c = m.kind == Message::Error ? bad() : m.kind == Message::Warning ? warn() : text2();
            if (!m.where.empty()) {
                if (mono) ImGui::PushFont(mono);
                ImGui::PushStyleColor(ImGuiCol_Text, accent());
                ImGui::TextUnformatted(m.where.c_str());
                ImGui::PopStyleColor();
                if (mono) ImGui::PopFont();
                ImGui::SameLine();
            }
            wrapped(m.text, c);
        }
        if (!problems && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4.0f) ImGui::SetScrollHereY(1.0f);
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void drawDetails(Script& s) {
    const float sc = uiScale();
    ImFont* title = font(&HorizonStyle::font_title);
    const std::string name = s.hasManifest && !s.manifest.name.empty() ? s.manifest.name : s.id;
    if (title) ImGui::PushFont(title);
    ImGui::TextUnformatted(name.c_str());
    if (title) ImGui::PopFont();
    std::string meta = s.id;
    if (s.hasManifest) {
        meta += "  \xC2\xB7  " + s.manifest.version;
        if (!s.manifest.author.empty()) meta += "  \xC2\xB7  " + s.manifest.author;
    }
    mutedText(meta);
    if (s.hasManifest && !s.manifest.description.empty()) wrapped(s.manifest.description, text2());

    // state
    ImGui::Spacing();
    dot(stateColor(s.state));
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, stateColor(s.state));
    ImGui::TextUnformatted(stateLabel(s.state));
    ImGui::PopStyleColor();
    if (!s.stateText.empty()) {
        ImGui::SameLine();
        wrapped(s.stateText, text2());
    }

    // buttons
    // buttons: the next one starts a new line when it would not fit (nothing cut off in a small menu)
    ImGui::Spacing();
    const char* reloadL = HZ_ICON_REFRESH_CW_U8 " Reload";
    const char* folderL = HZ_ICON_FOLDER_OPEN_U8 " Open folder";
    const char* dataL = HZ_ICON_FOLDER_OPEN_U8 " Data folder";
    if (ImGui::Button(reloadL)) g_mgr.reload(s);
    if (kCanOpenFolders) {
        sameLineIfFits(buttonWidth(folderL));
        if (ImGui::Button(folderL)) openFolder(s.folder);
        sameLineIfFits(buttonWidth(dataL));
        if (ImGui::Button(dataL)) openFolder(s.dataFolder);
    }
    if (s.loaded()) {
        char b[96];
        snprintf(b, sizeof(b), "last call %.2f ms, slowest %.2f ms", s.lastMs, s.maxMs);
        mutedText(b);
    }

    // permissions, online, games: neutral tags that wrap
    if (s.hasManifest) {
        ImGui::Spacing();
        const uint32_t perms[] = {PermUi, PermSettings, PermReadGame, PermGameControl};
        bool any = false;
        for (uint32_t p : perms) {
            if (!(s.manifest.perms & p)) continue;
            if (any) sameLineIfFits(chipSize(permLabel(p)).x);
            chip(permLabel(p), p == PermGameControl ? warn() : text2());
            any = true;
        }
        const char* online = s.manifest.online == OnlineMode::OnlineOk ? "Online OK" : "Solo only";
        if (any) sameLineIfFits(chipSize(online).x);
        chip(online, text2());
        const std::string games = gamesText(s.manifest.games);
        sameLineIfFits(chipSize(games.c_str()).x);
        chip(games.c_str(), muted());
        if (!any) mutedText("No permissions: log, time and its own data files only.");
    }

    ImGui::Spacing();
    char hdr[64];
    snprintf(hdr, sizeof(hdr), "Problems (%d)###problems", s.errorCount + s.warningCount);
    ImGui::SeparatorText(hdr);
    drawMessages(s, true);
    if (s.errorCount + s.warningCount && smallButton("Clear")) {
        s.messages.erase(std::remove_if(s.messages.begin(), s.messages.end(), [](const Message& m) { return m.kind == Message::Error || m.kind == Message::Warning; }),
                         s.messages.end());
        s.errorCount = s.warningCount = 0;
    }

    bool hasSettings = false;
    for (const ScriptSetting& st : s.settings) hasSettings |= !st.meta.hidden;
    if (hasSettings) {
        ImGui::SeparatorText("Settings");
        drawSettings(s);
    }
    if (s.cb[CbRenderMenu] && (s.manifest.perms & PermUi)) {
        ImGui::SeparatorText("Script page");
        if (s.state == ScriptState::Running) {
            ImGui::PushID(s.id.c_str());
            g_mgr.renderMenu(s);
            ImGui::PopID();
        } else {
            mutedText("Shown while the script runs.");
        }
    }
    ImGui::SeparatorText("Log");
    drawMessages(s, false);
    (void)sc;
}

void drawScriptsTab() {
    if (!g_mgr.ready()) {
        wrapped("The script engine did not start: " + g_initError, bad());
        return;
    }
    const float s = uiScale();
    auto& scripts = g_mgr.scripts();
    int running = 0;
    for (auto& sp : scripts) running += sp->state == ScriptState::Running;
    char line[128];
    snprintf(line, sizeof(line), "%d script%s, %d running", static_cast<int>(scripts.size()), scripts.size() == 1 ? "" : "s", running);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(line);
    if (kCanOpenFolders) {
        sameLineIfFits(buttonWidth(HZ_ICON_FOLDER_OPEN_U8 " Scripts folder"));
        if (ImGui::Button(HZ_ICON_FOLDER_OPEN_U8 " Scripts folder")) openFolder(g_mgr.scriptsDir());
    }
    sameLineIfFits(buttonWidth(HZ_ICON_REFRESH_CW_U8 " Reload all"));
    if (ImGui::Button(HZ_ICON_REFRESH_CW_U8 " Reload all")) {
        g_mgr.rescan();
        g_mgr.reloadAll();
    }
    if (g_cp) wrapped("Competition Patch is loaded: scripts with game control stay off. Reading the game stays allowed.", warn());
    if (g_mgr.online) wrapped("Online: solo-only scripts are paused.", warn());
    ImGui::Spacing();

    if (scripts.empty()) {
        wrapped("No scripts yet. Put a folder with info.toml and a .as file into " + shownPath(g_mgr.scriptsDir()) +
                    " - it loads on its own. Guide: github.com/cheatoskar/horizon-client/blob/main/docs/scripting.md",
                text2());
        return;
    }
    if (g_selected.empty() || !g_mgr.find(g_selected)) g_selected = scripts.front()->id;

    // the list: 250 px, narrower in a small menu so the details keep room
    const float listW = std::max(150.0f * s, std::min(250.0f * s, ImGui::GetContentRegionAvail().x * 0.34f));
    float height = ImGui::GetContentRegionAvail().y;
    if (height < 420.0f * s) height = 420.0f * s;
    if (ImGui::BeginChild("##list", ImVec2(listW, height), ImGuiChildFlags_Borders)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        for (auto& sp : scripts) {
            Script& sc = *sp;
            ImGui::PushID(sc.id.c_str());
            // one row: switch, then name and state. Selected like the menu's own lists: a light row with an accent
            // bar at its left edge, no orange fill.
            const ImVec2 rowPos = ImGui::GetCursorScreenPos();
            const float rowW = ImGui::GetContentRegionAvail().x;
            const float lineH = ImGui::GetTextLineHeight();
            const float rowH = std::max(ImGui::GetFrameHeight(), lineH * 2.0f + 2.0f * s) + 10.0f * s;
            const bool selected = g_selected == sc.id;
            ImGui::SetNextItemAllowOverlap();
            if (ImGui::InvisibleButton("##sel", ImVec2(rowW, rowH))) {
                g_selected = sc.id;
                g_host->set_string(g_host->plugin, "Selected", g_selected.c_str()); // the tab opens on it next time
            }
            const bool hov = ImGui::IsItemHovered();
            const float rr = themeRadius(8.0f * s);
            if (selected) {
                dl->AddRectFilled(rowPos, ImVec2(rowPos.x + rowW, rowPos.y + rowH), ImGui::GetColorU32(rowColour(true, 0.07f)), rr);
                dl->AddRectFilled(ImVec2(rowPos.x, rowPos.y + rowH * 0.25f), ImVec2(rowPos.x + 3.0f * s, rowPos.y + rowH * 0.75f),
                                  ImGui::ColorConvertFloat4ToU32(accent()), 2.0f * s);
            } else if (hov) {
                dl->AddRectFilled(rowPos, ImVec2(rowPos.x + rowW, rowPos.y + rowH), ImGui::GetColorU32(rowColour(false, 0.04f)), rr);
            }
            ImGui::SetCursorScreenPos(ImVec2(rowPos.x + 8.0f * s, rowPos.y + (rowH - ImGui::GetFrameHeight()) * 0.5f));
            bool on = sc.enabled;
            if (ImGui::Checkbox("##on", &on)) g_mgr.setEnabled(sc, on);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(on ? "On" : "Off");
            const float tx = ImGui::GetItemRectMax().x + 10.0f * s;
            const float ty = rowPos.y + (rowH - lineH * 2.0f - 2.0f * s) * 0.5f;
            const std::string name = sc.hasManifest && !sc.manifest.name.empty() ? sc.manifest.name : sc.id;
            std::string sub = stateLabel(sc.state);
            if (sc.errorCount) sub += "  \xC2\xB7  " + std::to_string(sc.errorCount) + (sc.errorCount == 1 ? " error" : " errors");
            dl->PushClipRect(ImVec2(tx, rowPos.y), ImVec2(rowPos.x + rowW - 4.0f * s, rowPos.y + rowH), true);
            dl->AddText(ImVec2(tx, ty), ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
            dl->AddText(ImVec2(tx, ty + lineH + 2.0f * s), ImGui::ColorConvertFloat4ToU32(stateColor(sc.state)), sub.c_str());
            dl->PopClipRect();
            ImGui::SetCursorScreenPos(ImVec2(rowPos.x, rowPos.y + rowH));
            ImGui::Dummy(ImVec2(rowW, 2.0f * s));
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    if (ImGui::BeginChild("##details", ImVec2(0, height), ImGuiChildFlags_AlwaysUseWindowPadding)) {
        if (Script* sel = g_mgr.find(g_selected)) drawDetails(*sel);
    }
    ImGui::EndChild();
}

void drawGeneralSettings() {
    const float s = uiScale();
    ImGui::PushItemWidth(260.0f * s);
    int limit = static_cast<int>(g_mgr.cfg.callLimitMs);
    if (ImGui::SliderInt("Time limit per call", &limit, 5, 200, "%d ms")) {
        g_mgr.cfg.callLimitMs = limit;
        g_host->set_int(g_host->plugin, "CallLimitMs", limit);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A script call that runs longer is stopped (Main() and global initialisers get 4x).");
    int reads = g_mgr.cfg.readLimit;
    if (ImGui::SliderInt("Game reads per frame", &reads, 500, 20000)) {
        g_mgr.cfg.readLimit = reads;
        g_host->set_int(g_host->plugin, "ReadLimit", reads);
    }
    ImGui::PopItemWidth();
    bool hide = g_mgr.cfg.hideInCaptures;
    if (ImGui::Checkbox("Hide script overlays in photos and videos", &hide)) {
        g_mgr.cfg.hideInCaptures = hide;
        g_host->set_int(g_host->plugin, "HideInCaptures", hide ? 1 : 0);
    }
    // the Ctrl+F4 hotkey, for a phone without keys
    if (touchUi() && ImGui::Button("Show widgets")) g_mgr.peek();
    ImGui::Spacing();
    mutedText("Scripts folder: " + shownPath(g_mgr.scriptsDir()));
    char b[96];
    snprintf(b, sizeof(b), "AngelScript %s", ANGELSCRIPT_VERSION_STRING);
    mutedText(b);
}

void HORIZON_CALL drawScriptsPanel(void*) {
    if (g_imgui && g_host) drawScriptsTab();
}

void HORIZON_CALL drawOptionsPanel(void*) {
    if (g_imgui && g_host) drawGeneralSettings();
}

// ---------------------------------------------------------------- script widgets ------------------
// One host panel per UI::AddWidget of a running script. The entries stay allocated until Shutdown (their
// address is the panel's user pointer); "live" says whether the host has the panel right now.
struct WidgetReg {
    std::string key, script, widget, title;
    float x = 1.0f, y = 0.0f;
    bool live = false;
};
std::vector<std::unique_ptr<WidgetReg>> g_widgets;

std::string slug(const std::string& in, size_t maxLen) {
    std::string o;
    for (char c : in) {
        if (o.size() >= maxLen) break;
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        const bool good = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (good) o += c;
        else if (!o.empty() && o.back() != '-') o += '-';
    }
    while (!o.empty() && o.back() == '-') o.pop_back();
    return o.empty() ? std::string("x") : o;
}

// "w-<script>-<widget>-<hash>": [a-z0-9-], at most 38 characters, stable for a script id + widget id.
std::string widgetKey(const std::string& script, const std::string& id) {
    uint32_t h = 0x811c9dc5u;
    for (char c : script + "/" + id) h = (h ^ static_cast<unsigned char>(c)) * 0x01000193u;
    char hx[8];
    snprintf(hx, sizeof(hx), "%06x", h & 0xffffffu);
    return "w-" + slug(script, 16) + "-" + slug(id, 12) + "-" + hx;
}

// 0..1 per axis -> the host's slot (left/centre/right, top/middle/bottom).
float slotFraction(float v) { return v < 0.25f ? 0.05f : v > 0.75f ? 0.9f : 0.45f; }

void HORIZON_CALL drawWidget(void* user) {
    WidgetReg* w = static_cast<WidgetReg*>(user);
    if (!g_host || !g_enabled || !g_mgr.ready() || !w || !w->live) return;
    if (Script* s = g_mgr.find(w->script)) g_mgr.renderWidget(*s, w->widget);
}

// Registers the widgets of running scripts and removes the others (game thread, once a frame).
void syncWidgets() {
    if (!g_host || !g_panels || !g_host->register_panel || !g_host->unregister_panel) return;
    std::vector<WidgetReg*> wanted;
    for (auto& sp : g_mgr.scripts()) {
        Script& s = *sp;
        if (s.state != ScriptState::Running || !(s.manifest.perms & PermUi) || !s.cb[CbRenderWidget]) continue;
        for (const WidgetDef& d : s.widgets) {
            const std::string key = widgetKey(s.id, d.id);
            WidgetReg* r = nullptr;
            for (auto& e : g_widgets)
                if (e->key == key) r = e.get();
            if (!r) {
                g_widgets.push_back(std::make_unique<WidgetReg>());
                r = g_widgets.back().get();
                r->key = key;
                r->script = s.id;
                r->widget = d.id;
            }
            const bool changed = !r->live || r->title != d.title || r->x != d.x || r->y != d.y;
            r->title = d.title;
            r->x = d.x;
            r->y = d.y;
            if (changed) {
                HorizonPanelDef def = {};
                def.size = sizeof(def);
                def.key = r->key.c_str();
                def.title = r->title.c_str();
                def.icon = HZ_ICON_SCROLL_TEXT;
                def.flags = HORIZON_PANEL_HUD | HORIZON_PANEL_START_HIDDEN;
                def.draw = drawWidget;
                def.user = r;
                def.default_x = slotFraction(r->x);
                def.default_y = slotFraction(r->y);
                def.default_w = 0.0f; // fits its content: resizing in layout mode scales it
                def.default_h = 0.0f;
                r->live = g_host->register_panel(g_host->plugin, &def) == HORIZON_OK;
            }
            if (r->live) wanted.push_back(r);
        }
    }
    for (auto& e : g_widgets)
        if (e->live && std::find(wanted.begin(), wanted.end(), e.get()) == wanted.end()) {
            g_host->unregister_panel(g_host->plugin, e->key.c_str());
            e->live = false;
        }
}

void dropWidgets() {
    if (g_host && g_host->unregister_panel)
        for (auto& e : g_widgets)
            if (e->live) g_host->unregister_panel(g_host->plugin, e->key.c_str());
    g_widgets.clear();
}

void HORIZON_CALL onPeekHotkey(void*) {
    if (g_enabled) g_mgr.peek();
}

} // namespace

extern "C" {

static const HorizonPluginInfo kInfo = {
    HORIZON_ABI,
    "scripts",
    "Horizon Scripts",
    "0.2.3",
    HORIZON_GAME_ESWC | HORIZON_GAME_SUNRISE | HORIZON_GAME_ORIGINAL | HORIZON_GAME_TMNF | HORIZON_GAME_TMUF,
    HORIZON_CAP_OVERLAY | HORIZON_CAP_GAME_EVENTS | HORIZON_CAP_GAME_CONTROL, // page = two panels (ABI 1.2), no DrawMenu
    HORIZON_FLAG_ONLINE_OK | HORIZON_FLAG_LIVE_TOGGLE,
    "cheatoskar",
    "Runs scripts from horizon\\scripts.",
    HORIZON_ABI_MINOR,
};

HORIZON_EXPORT const HorizonPluginInfo* HORIZON_CALL HorizonPlugin_Info(void) { return &kInfo; }

HORIZON_EXPORT int32_t HORIZON_CALL HorizonPlugin_Init(const HorizonHostApi* host) {
    if (!host || host->abi != HORIZON_ABI) return 1;
    g_host = host;
    g_imgui = horizon_imgui_attach(host);
    if (!g_imgui) host->log(host->plugin, HORIZON_LOG_WARN, "ImGui attach failed: no page, no script UI");
    const HorizonGameInfo* gi = host->game_info();
    const std::wstring gameFolder = widen(gi && gi->game_folder ? gi->game_folder : "");
    std::wstring scriptsDir = gameFolder + L"horizon\\scripts\\";
#ifdef HZ_OPENTMF
    // OpenTMF: <data>/scripts/ (game_info()->scripts_folder); the IO data in <data>/plugins/data/scripts/<id>/ as below
    const OtmfGameInfo* og = hzot::host() && hzot::host()->game_info ? hzot::host()->game_info() : nullptr;
    if (OTMF_HAS(OtmfGameInfo, og, scripts_folder) && og->scripts_folder && *og->scripts_folder) scriptsDir = widen(og->scripts_folder);
#endif
    const wchar_t* df = host->data_folder_w ? host->data_folder_w(host->plugin) : nullptr;
    const std::wstring dataDir = df && *df ? std::wstring(df) : gameFolder + L"horizon\\data\\scripts\\";
    loadConfig();
    char sel[96];
    host->get_string(host->plugin, "Selected", "", sel, sizeof(sel));
    g_selected = sel;
    if (!g_mgr.init(host, scriptsDir, dataDir, gi ? gi->game : 0)) {
        g_initError = "AngelScript could not be set up (see the log).";
        host->log(host->plugin, HORIZON_LOG_ERROR, "script engine did not start");
    }
    host->subscribe(host->plugin, HORIZON_EVENT_BIT(HORIZON_EVENT_MAP_LOADED) | HORIZON_EVENT_BIT(HORIZON_EVENT_RACE_START) |
                                      HORIZON_EVENT_BIT(HORIZON_EVENT_RESPAWN) | HORIZON_EVENT_BIT(HORIZON_EVENT_CHECKPOINT) |
                                      HORIZON_EVENT_BIT(HORIZON_EVENT_FINISH) | HORIZON_EVENT_BIT(HORIZON_EVENT_RACE_END) |
                                      HORIZON_EVENT_BIT(HORIZON_EVENT_MENU_ENTERED) | HORIZON_EVENT_BIT(HORIZON_EVENT_ONLINE_CHANGED) |
                                      HORIZON_EVENT_BIT(HORIZON_EVENT_GAME_STATE));
    if (host->abi_minor >= 2 && host->register_panel) {
        HorizonPanelDef d = {};
        d.size = sizeof(d);
        d.key = "scripts";
        d.title = "Scripts";
        d.icon = HZ_ICON_SCROLL_TEXT;
        d.flags = HORIZON_PANEL_MENU_PAGE;
        d.draw = drawScriptsPanel;
        d.default_x = 0.1f;
        d.default_y = 0.1f;
        d.default_w = 0.6f;
        d.default_h = 0.7f;
        g_panels = host->register_panel(host->plugin, &d) == HORIZON_OK;
        d.key = "options";
        d.title = "Options";
        d.icon = HZ_ICON_SLIDERS_HORIZONTAL;
        d.draw = drawOptionsPanel;
        d.default_w = 0.3f;
        d.default_h = 0.3f;
        g_panels = host->register_panel(host->plugin, &d) == HORIZON_OK && g_panels;
    }
    // one hotkey for all scripts: calls OnPeek(), e.g. Clock and Map Info show themselves again for a while
    if (host->register_hotkey) host->register_hotkey(host->plugin, "peek", "Show script widgets", "Ctrl+F4", onPeekHotkey, nullptr);
    if (!g_panels) host->log(host->plugin, HORIZON_LOG_WARN, "this host has no panels (ABI 1.2): scripts run, but the Scripts page needs host 0.2.0 or newer");
    if (g_mgr.ready()) {
        updateGate();
        g_mgr.tick(tickMs()); // first scan: scripts load right away
    }
    host->log(host->plugin, HORIZON_LOG_INFO, "AngelScript %s, scripts folder %s, %u scripts", ANGELSCRIPT_VERSION_STRING,
              shownPath(scriptsDir).c_str(), static_cast<unsigned>(g_mgr.scripts().size()));
    return 0;
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_Shutdown(void) {
    dropWidgets();
    g_mgr.shutdown();
    g_host = nullptr;
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_SetEnabled(int32_t enabled) { g_enabled = enabled != 0; }

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_DrawOverlay(void) {
    if (!g_host || !g_mgr.ready()) return;
    const uint64_t us = Budget::qpcMicros();
    if (g_lastFrameUs) g_mgr.frameMs = static_cast<float>(us - g_lastFrameUs) / 1000.0f;
    g_lastFrameUs = us;
    updateGate();
    g_mgr.tick(tickMs());
    syncWidgets();
    reflectionBeginFrame(g_mgr.cfg.readLimit);
    if (!g_imgui || !g_enabled) return;
    const bool capture = g_host->abi_minor >= 2 && g_host->host_flags && (g_host->host_flags() & HORIZON_HOST_FLAG_CAPTURE);
    if (capture && g_mgr.cfg.hideInCaptures) return;
    g_mgr.render();
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_OnEvent(const HorizonEvent* e) {
    if (!g_host || !e || !g_mgr.ready() || !g_enabled) return;
    if (e->type == HORIZON_EVENT_ONLINE_CHANGED) {
        updateGate();
        return;
    }
    updateGate();
    g_mgr.dispatch(*e);
}

} // extern "C"

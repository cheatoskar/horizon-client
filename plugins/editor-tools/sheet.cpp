#include "sheet.h"

#include <math.h>
#include <string.h>

#include <deque>

#include "area.h"

namespace sheet {
namespace {

constexpr ImU32 kInk = IM_COL32(205, 207, 207, 255), kWhite = IM_COL32(255, 255, 255, 255), kOn = IM_COL32(250, 228, 0, 255),
                kOff = IM_COL32(122, 122, 122, 255), kLineCol = IM_COL32(120, 120, 120, 255), kBad = IM_COL32(255, 140, 110, 255),
                kDim = IM_COL32(170, 172, 172, 255);

enum class Icon { Corner1, Corner2, Mark, Mode, Fill, Swap, Clear, Shapes, Copy, Cut, Paste, Turn, Mirror, Move, Undo, Redo };

struct Line { bool ok; std::string text; double at; };
std::deque<Line> g_log;
std::vector<std::string> g_history;
int g_historyAt = -1;
char g_input[256] = "";
bool g_focus = false, g_scroll = false, g_folded = false, g_typing = false;
bool g_toEnd = false;      // the line was changed from outside: cursor behind it, nothing marked
int g_cursor = 0;          // in the line, from the last frame
editor::Suggestions g_tab; // Tab again takes the next one as long as the line stays as Tab left it
size_t g_tabAt = 0;
std::string g_tabLine;
bool g_shapes = false, g_move = false, g_moveBlocks = true;
int g_radius = 5, g_steps = 1;
const std::vector<std::string>* g_names = nullptr;
const std::vector<editor::CommandInfo>* g_actions = nullptr;

// r is square; the drawings use a grid from 0 to 1.
void icon(ImDrawList* d, Icon which, ImVec2 o, float w, ImU32 ink) {
    const float pen = w * 0.07f;
    auto at = [&](float x, float y) { return ImVec2(o.x + x * w, o.y + y * w); };
    auto line = [&](float x, float y, float x2, float y2) { d->AddLine(at(x, y), at(x2, y2), ink, pen); };
    auto frame = [&](float x, float y, float x2, float y2) { d->AddRect(at(x, y), at(x2, y2), ink, 0.0f, 0, pen); };
    auto solid = [&](float x, float y, float x2, float y2) { d->AddRectFilled(at(x, y), at(x2, y2), ink); };
    auto arrow = [&](float x, float y, float dx, float dy) {
        for (float s : {-1.0f, 1.0f}) line(x, y, x - 0.18f * dx + 0.15f * s * dy, y - 0.18f * dy + 0.15f * s * dx);
    };
    auto corner = [&](float x, float y, float dx, float dy) { line(x, y, x + 0.25f * dx, y); line(x, y, x, y + 0.25f * dy); };
    auto corners = [&] { corner(0.05f, 0.05f, 1, 1); corner(0.95f, 0.05f, -1, 1); corner(0.05f, 0.95f, 1, -1); corner(0.95f, 0.95f, -1, -1); };
    auto arc = [&](float from, float to) {
        d->PathArcTo(at(0.5f, 0.55f), 0.38f * w, from, to, 24);
        d->PathStroke(ink, 0, pen);
    };
    switch (which) {
    case Icon::Corner1:
    case Icon::Corner2: {
        const bool first = which == Icon::Corner1;
        frame(0.05f, 0.05f, 0.95f, 0.95f);
        if (first) solid(0.02f, 0.62f, 0.38f, 0.98f);
        else solid(0.62f, 0.02f, 0.98f, 0.38f);
        break;
    }
    case Icon::Mark: // an area and the pointer at its corner
        corners();
        d->AddTriangleFilled(at(0.36f, 0.3f), at(0.36f, 0.78f), at(0.72f, 0.62f), ink);
        break;
    case Icon::Mirror:
        for (int i = 0; i < 4; i++) line(0.5f, 0.05f + 0.25f * i, 0.5f, 0.2f + 0.25f * i);
        d->AddTriangle(at(0.38f, 0.2f), at(0.38f, 0.8f), at(0.04f, 0.8f), ink, pen);
        d->AddTriangleFilled(at(0.62f, 0.2f), at(0.62f, 0.8f), at(0.96f, 0.8f), ink);
        break;
    case Icon::Mode:
        frame(0.05f, 0.05f, 0.65f, 0.65f);
        frame(0.35f, 0.35f, 0.95f, 0.95f);
        solid(0.35f, 0.35f, 0.65f, 0.65f);
        break;
    case Icon::Fill: corners(); solid(0.2f, 0.2f, 0.8f, 0.8f); break;
    case Icon::Swap:
        frame(0.02f, 0.05f, 0.38f, 0.41f);
        solid(0.62f, 0.59f, 0.98f, 0.95f);
        line(0.5f, 0.22f, 0.8f, 0.22f);
        line(0.8f, 0.22f, 0.8f, 0.5f);
        arrow(0.8f, 0.52f, 0, 1);
        break;
    case Icon::Clear: corners(); line(0.28f, 0.28f, 0.72f, 0.72f); line(0.72f, 0.28f, 0.28f, 0.72f); break;
    case Icon::Shapes:
        d->AddCircle(at(0.36f, 0.36f), 0.31f * w, ink, 24, pen);
        frame(0.45f, 0.45f, 0.95f, 0.95f);
        break;
    case Icon::Copy: frame(0.08f, 0.05f, 0.65f, 0.7f); frame(0.35f, 0.3f, 0.92f, 0.95f); break;
    case Icon::Cut:
        line(0.25f, 0.03f, 0.68f, 0.7f);
        line(0.75f, 0.03f, 0.32f, 0.7f);
        d->AddCircle(at(0.24f, 0.82f), 0.13f * w, ink, 16, pen);
        d->AddCircle(at(0.76f, 0.82f), 0.13f * w, ink, 16, pen);
        break;
    case Icon::Paste:
        frame(0.15f, 0.15f, 0.85f, 0.97f);
        solid(0.32f, 0.03f, 0.68f, 0.25f);
        line(0.3f, 0.5f, 0.7f, 0.5f);
        line(0.3f, 0.72f, 0.7f, 0.72f);
        break;
    case Icon::Turn: arc(-1.05f, 3.6f); arrow(0.69f, 0.22f, -0.86f, -0.5f); break;
    case Icon::Move:
        line(0.5f, 0.05f, 0.5f, 0.95f);
        line(0.05f, 0.5f, 0.95f, 0.5f);
        arrow(0.5f, 0.03f, 0, -1); arrow(0.5f, 0.97f, 0, 1); arrow(0.03f, 0.5f, -1, 0); arrow(0.97f, 0.5f, 1, 0);
        break;
    case Icon::Undo:
    case Icon::Redo: {
        const float m = which == Icon::Undo ? 1.0f : -1.0f, x0 = which == Icon::Undo ? 0.0f : 1.0f;
        auto X = [&](float x) { return x0 + m * x; };
        d->AddBezierCubic(at(X(0.08f), 0.4f), at(X(0.6f), 0.2f), at(X(0.98f), 0.4f), at(X(0.88f), 0.88f), ink, pen, 24);
        line(X(0.08f), 0.4f, X(0.3f), 0.14f);
        line(X(0.08f), 0.4f, X(0.36f), 0.6f);
        break;
    }
    }
}

struct Tool {
    Icon icon;
    const char* name;
    const char* key;  // may be ""
    const char* what; // tooltip
    bool enabled, on;
    const char* command; // null = the caller acts
};

// A row of symbols as wide as the sheet. Returns the one clicked, -1 for none.
int row(const View& v, const Tool* tools, int n, float wide) {
    const float s = v.scale, cell = wide / n, high = 54 * s, size = 22 * s;
    ImDrawList* d = ImGui::GetWindowDrawList();
    int clicked = -1;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    for (int i = 0; i < n; i++) {
        const Tool& t = tools[i];
        const ImVec2 p(start.x + cell * i, start.y);
        ImGui::SetCursorScreenPos(p);
        ImGui::PushID(t.name);
        ImGui::BeginDisabled(!t.enabled);
        if (ImGui::InvisibleButton("tool", ImVec2(cell, high))) clicked = i;
        ImGui::EndDisabled();
        ImGui::PopID();
        const bool hover = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
        if (hover) ImGui::SetTooltip("%s%s%s%s\n%s", t.name, t.key[0] ? " (" : "", t.key, t.key[0] ? ")" : "", t.what);
        const ImU32 ink = !t.enabled ? kOff : t.on ? kOn : hover ? kWhite : kInk;
        if (hover && t.enabled) d->AddRectFilled(p, ImVec2(p.x + cell, p.y + high), IM_COL32(255, 255, 255, 22), 6 * s);
        icon(d, t.icon, ImVec2(floorf(p.x + (cell - size) / 2), floorf(p.y + 6 * s)), size, ink);
        const float fs = v.small->FontSize;
        const ImVec2 ts = v.small->CalcTextSizeA(fs, FLT_MAX, 0, t.name);
        d->AddText(v.small, fs, ImVec2(floorf(p.x + (cell - ts.x) / 2), floorf(p.y + 33 * s)), ink, t.name);
    }
    ImGui::SetCursorScreenPos(ImVec2(start.x, start.y + high));
    ImGui::Dummy(ImVec2(wide, 0));
    return clicked;
}

void rule(const View& v, float wide) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y + 2 * v.scale), ImVec2(p.x + wide, p.y + 2 * v.scale), kLineCol, 1.0f);
    ImGui::Dummy(ImVec2(wide, 5 * v.scale));
}

void number(const View& v, const char* label, int* value, int lo, int hi) {
    const float side = ImGui::GetFrameHeight();
    ImGui::PushID(label);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s  %d", label, *value);
    ImGui::SameLine(96 * v.scale);
    if (ImGui::Button("-", ImVec2(side, 0)) && *value > lo) (*value)--;
    ImGui::SameLine(0, 4 * v.scale);
    if (ImGui::Button("+", ImVec2(side, 0)) && *value < hi) (*value)++;
    ImGui::PopID();
}

// Buttons of equal width that fill the sheet.
int words(const View& v, const char* const* names, int n, float wide, bool enabled) {
    const float gap = 4 * v.scale, w = (wide - gap * (n - 1)) / n;
    int clicked = -1;
    ImGui::BeginDisabled(!enabled);
    for (int i = 0; i < n; i++) {
        if (i) ImGui::SameLine(0, gap);
        if (ImGui::Button(names[i], ImVec2(w, 0))) clicked = i;
    }
    ImGui::EndDisabled();
    return clicked;
}

// The line with one suggestion in it. A single one goes on to the next word right away.
std::string filled(const std::string& line, const editor::Suggestions& s, size_t which, size_t* cursor) {
    std::string t = s.list[which].text;
    if (s.list.size() == 1 && s.more) t += ' ';
    *cursor = s.from + t.size();
    return line.substr(0, s.from) + t + line.substr(s.to);
}

// Up and down: earlier commands. Tab: the suggestions, one after the other.
int onEdit(ImGuiInputTextCallbackData* d) {
    if (d->EventFlag == ImGuiInputTextFlags_CallbackAlways) {
        if (g_toEnd) { d->CursorPos = d->BufTextLen; d->ClearSelection(); }
        g_toEnd = false;
        g_cursor = d->CursorPos;
    } else if (d->EventFlag == ImGuiInputTextFlags_CallbackHistory) {
        const int n = int(g_history.size());
        if (!n) return 0;
        if (d->EventKey == ImGuiKey_UpArrow) g_historyAt = g_historyAt < 0 ? n - 1 : g_historyAt > 0 ? g_historyAt - 1 : 0;
        else if (g_historyAt >= 0 && ++g_historyAt >= n) g_historyAt = -1;
        d->DeleteChars(0, d->BufTextLen);
        if (g_historyAt >= 0) d->InsertChars(0, g_history[size_t(g_historyAt)].c_str());
    } else if (d->EventFlag == ImGuiInputTextFlags_CallbackCompletion && g_names && g_actions) {
        const std::string line(d->Buf, size_t(d->BufTextLen));
        size_t cursor = 0;
        std::string t;
        if (!g_tabLine.empty() && line == g_tabLine && g_tab.list.size() > 1) {
            g_tabAt = (g_tabAt + 1) % g_tab.list.size();
            const std::string base = line.substr(0, g_tab.from);
            t = base + g_tab.list[g_tabAt].text;
            cursor = t.size();
        } else {
            g_tab = editor::suggest(line, size_t(d->CursorPos), *g_actions, *g_names);
            g_tabAt = 0;
            if (g_tab.list.empty()) return 0;
            t = filled(line, g_tab, 0, &cursor);
        }
        if (t.size() >= size_t(d->BufSize)) return 0;
        d->DeleteChars(0, d->BufTextLen);
        d->InsertChars(0, t.c_str());
        d->CursorPos = int(cursor);
        g_tabLine = t;
    }
    return 0;
}

void colored(ImU32 c, const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

// What fits the line so far, above it. A click takes it.
void suggestions(const View& v, float wide) {
    const std::string line = g_input;
    const bool tabbing = !g_tabLine.empty() && line == g_tabLine && g_tab.list.size() > 1;
    const editor::Suggestions s = tabbing ? g_tab : editor::suggest(line, size_t((std::max)(0, g_cursor)), *v.actions, *v.names);
    if (s.command && *s.command->args) colored(kOn, (std::string("//") + s.command->name + " " + s.command->args).c_str());
    if (s.list.empty()) return;
    constexpr size_t kRows = 7;
    const size_t first = tabbing && g_tabAt >= kRows ? g_tabAt - kRows + 1 : 0, last = (std::min)(s.list.size(), first + kRows);
    const float high = ImGui::GetTextLineHeight() + 4 * v.scale;
    ImDrawList* d = ImGui::GetWindowDrawList();
    for (size_t i = first; i < last; i++) {
        ImGui::PushID(int(i));
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("take", ImVec2(wide, high));
        const bool hover = ImGui::IsItemHovered(), on = tabbing && i == g_tabAt;
        d->AddRectFilled(p, ImVec2(p.x + wide, p.y + high), hover || on ? IM_COL32(255, 255, 255, 40) : IM_COL32(0, 0, 0, 70));
        const float fs = v.small->FontSize, y = p.y + 2 * v.scale;
        d->PushClipRect(p, ImVec2(p.x + wide, p.y + high), true);
        d->AddText(v.small, fs, ImVec2(p.x + 6 * v.scale, y), on ? kOn : kWhite, s.list[i].text.c_str());
        const float w = v.small->CalcTextSizeA(fs, FLT_MAX, 0, s.list[i].text.c_str()).x;
        d->AddText(v.small, fs, ImVec2(p.x + w + 14 * v.scale, y), kDim, s.list[i].what.c_str());
        d->PopClipRect();
        if (hover && ImGui::IsMouseClicked(0)) { // at the press: the line loses the keyboard with it
            size_t cursor = 0;
            std::string t = filled(line, s, i, &cursor);
            if (s.list.size() > 1 && t.back() != ' ') t += ' ';
            strncpy_s(g_input, t.c_str(), _TRUNCATE);
            g_cursor = int(strlen(g_input));
            g_tabLine.clear();
            g_focus = g_toEnd = true;
        }
        ImGui::PopID();
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + high));
    }
    ImGui::Dummy(ImVec2(wide, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, kDim);
    if (s.list.size() > last) ImGui::Text("Tab: next    %d more", int(s.list.size() - last));
    else ImGui::TextUnformatted("Tab: next");
    ImGui::PopStyleColor();
}

void commandLine(const View& v, float wide, std::vector<std::string>* out) {
    const double now = ImGui::GetTime();
    if (g_typing && (g_input[0] || g_log.empty() || now - g_log.back().at > 6.0)) {
        suggestions(v, wide);
    } else if (!g_log.empty() && now - g_log.back().at < 12.0) { // answers stay for a while
        const float lineHigh = ImGui::GetTextLineHeightWithSpacing();
        float need = 0;
        for (const Line& l : g_log) need += ImGui::CalcTextSize(l.text.c_str(), nullptr, false, wide - 12 * v.scale).y + ImGui::GetStyle().ItemSpacing.y;
        ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 70));
        ImGui::BeginChild("##answers", ImVec2(wide, (std::min)(need, lineHigh * 9)), ImGuiChildFlags_None, ImGuiWindowFlags_NoNav);
        for (const Line& l : g_log) colored(l.ok ? kWhite : kBad, l.text.c_str());
        if (g_scroll) ImGui::SetScrollHereY(1.0f);
        g_scroll = false;
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
    if (g_focus) ImGui::SetKeyboardFocusHere();
    g_focus = false;
    ImGui::SetNextItemWidth(wide);
    const std::string hint = std::string("Command (") + v.keys[kLine] + ")";
    if (ImGui::InputTextWithHint("##command", hint.c_str(), g_input, sizeof(g_input),
                                 ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory | ImGuiInputTextFlags_CallbackCompletion |
                                     ImGuiInputTextFlags_CallbackAlways, onEdit)) {
        if (g_input[0]) {
            note(true, std::string("> ") + g_input);
            if (g_history.empty() || g_history.back() != g_input) g_history.push_back(g_input);
            out->push_back(g_input);
            g_focus = true; // stays in the line for the next command, an empty Enter leaves it
        }
        g_historyAt = -1;
        g_input[0] = 0;
        g_cursor = 0;
        g_tabLine.clear();
    }
    g_typing = ImGui::IsItemActive() || g_focus;
}

// The next step, in one line.
std::string nextStep(const View& v) {
    if (!v.ready) return "Go back to placing blocks.";
    if (v.mouse == 1) return "Click a block or cell for one corner.";
    if (v.mouse == 2) return "Click the other corner.";
    if (v.mouse == 3) {
        std::string t = "Click to set the copy. " + std::to_string(v.fit) + (v.fit == 1 ? " block fits" : " blocks fit");
        if (v.replace) t += ", " + std::to_string(v.replace) + (v.replace == 1 ? " takes the place of others" : " take the place of others");
        if (v.out) t += ", " + std::to_string(v.out) + " left out";
        return t + ".";
    }
    if (!v.set[0] && !v.set[1]) return "1. Mark, then click two corners on the map.";
    if (!v.set[0] || !v.set[1]) return v.set[0] ? "2. Block in the other corner, then Pos 2." : "2. Block in the other corner, then Pos 1.";
    if (v.copied) return "3. Fill the area, or Paste the copy.";
    return v.hasBlocks ? "3. Fill, Copy or Clear the area." : "3. Fill the area.";
}

} // namespace

void note(bool ok, const std::string& text) {
    const double now = ImGui::GetTime();
    size_t at = 0;
    while (at <= text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        g_log.push_back({ok, text.substr(at, end - at), now});
        at = end + 1;
    }
    while (g_log.size() > 100) g_log.pop_front();
    g_scroll = true;
}

void typeCommand() { g_folded = false; g_focus = true; }
bool toggle() { g_folded = !g_folded; g_typing = false; return !g_folded; }
void unfold() { g_folded = false; }

void draw(const View& v, std::vector<std::string>* out) {
    const float s = v.scale, wide = 264 * s;
    g_names = v.names;
    g_actions = v.actions;
    ImGui::SetNextWindowPos(ImVec2(8 * s, 30 * s), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14 * s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.5f * s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(9 * s, 7 * s));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(16, 16));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4 * s, 3 * s));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6 * s, 4 * s));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5 * s);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(82, 83, 84, 240));
    ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(190, 192, 192, 255));
    ImGui::PushStyleColor(ImGuiCol_Text, kWhite);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(45, 46, 47, 255));
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(110, 112, 113, 255));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(140, 142, 143, 255));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(170, 172, 173, 255));
    ImGui::PushFont(v.text);
    // NoNav: Space and the arrows belong to the editor, they must not press the symbol clicked last
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing;
    if (ImGui::Begin("Editor Tools###hz-editor-tools", nullptr, flags)) {
        if (g_folded) {
            const float label = ImGui::CalcTextSize("Tools").x;
            if (ImGui::InvisibleButton("open", ImVec2(30 * s + label, 24 * s))) g_folded = false;
            const bool hover = ImGui::IsItemHovered();
            if (hover) ImGui::SetTooltip("Editor Tools (%s)", v.keys[kShow]);
            const ImVec2 p = ImGui::GetItemRectMin();
            icon(ImGui::GetWindowDrawList(), Icon::Fill, ImVec2(p.x + 2 * s, p.y + 2 * s), 20 * s, hover ? kWhite : kInk);
            ImGui::GetWindowDrawList()->AddText(ImVec2(p.x + 27 * s, p.y + (24 * s - ImGui::GetTextLineHeight()) / 2), kWhite, "Tools");
        } else {
            const bool both = v.ready && v.set[0] && v.set[1], blocks = both && v.hasBlocks, pasting = v.mouse == 3, fits = !v.block.empty() && v.blockFits;
            static const char* const kModes[3] = {"Keep", "Replace", "Overlap"};
            static const char* const kModeText[3] = {"Blocks in the way stay, nothing is put there.", "Blocks in the way are replaced.", "Blocks may stand in each other."};
            const int mode = v.occupied < 0 || v.occupied > 2 ? 1 : v.occupied;
            const Tool first[] = {
                {Icon::Mark, "Mark", v.keys[kMark], "Marks an area: click two corners. A block in the air counts too.", v.ready, v.mouse == 1 || v.mouse == 2, "mark"},
                {Icon::Corner1, "Pos 1", v.keys[kPos1], "One corner: the block you placed last. The key takes the cursor.", v.ready, v.set[0], "pos1 last"},
                {Icon::Corner2, "Pos 2", v.keys[kPos2], "The other corner: the block you placed last. The key takes the cursor.", v.ready, v.set[1], "pos2 last"},
                {Icon::Mode, kModes[mode], "", kModeText[mode], true, mode == 2, "mode"},
            };
            const Tool second[] = {
                {Icon::Fill, "Fill", v.keys[kFill], "Fills the area with the chosen block.", both && fits, false, "set hand"},
                {Icon::Swap, "Swap", "", "Turns every block of the area into the chosen one.", blocks && fits, false, "replace hand"},
                {Icon::Clear, "Clear", v.keys[kClear], "Takes all blocks out of the area.", blocks, false, "clear"},
                {Icon::Shapes, "Shapes", "", "Walls, sphere, cylinder, pyramid.", true, g_shapes, nullptr},
            };
            const Tool third[] = {
                {Icon::Copy, "Copy", v.keys[kCopy], "Remembers the blocks of the area.", blocks, false, "copy"},
                {Icon::Cut, "Cut", v.keys[kCut], "Remembers them and takes them away.", blocks, false, "cut"},
                {Icon::Paste, "Paste", v.keys[kPaste], "Hangs the copy at the cursor, a click sets it.", v.ready && v.copied > 0, pasting, "hang"},
                {Icon::Move, "Move", "", "Moves the blocks or just the area.", true, g_move, nullptr},
            };
            const Tool fourth[] = {
                {Icon::Turn, "Turn", "", pasting ? "Turns the copy, like the game's key for turning a block." : "Turns the area around its middle. Again for 180 and 270.", v.ready && (pasting || blocks), false, pasting ? "rotate 90" : "turn 90"},
                {Icon::Mirror, "Mirror", "", "Swaps left and right, as the cursor points.", v.ready && (pasting || blocks), false, pasting ? "flip" : "mirror"},
                {Icon::Undo, "Undo", v.keys[kUndo], "One step back.", v.ready, false, "undo"},
                {Icon::Redo, "Redo", v.keys[kRedo], "One step forward.", v.ready, false, "redo"},
            };
            auto act = [&](const Tool* t, int hit) { if (hit >= 0 && t[hit].command) out->push_back(t[hit].command); return hit; };

            // the block that Fill, Swap and the shapes use
            ImGui::PushFont(v.small);
            colored(kDim, "Block");
            ImGui::PopFont();
            colored(fits ? kOn : kBad, v.block.empty() ? "Choose a block below" : v.blockFits ? v.block.c_str() : (v.block + " (terrain)").c_str());
            if (!v.ready || (!v.block.empty() && v.blockFits)) colored(pasting && v.out ? kBad : kWhite, nextStep(v).c_str()); // the red line says it already
            if (pasting) { // what happens with blocks in the way, where the eyes are now
                const float gap = 4 * s;
                for (int i = 0; i < 3; i++) {
                    if (i) ImGui::SameLine(0, gap);
                    ImGui::PushStyleColor(ImGuiCol_Text, i == mode ? kOn : kWhite);
                    if (ImGui::Button(kModes[i], ImVec2((wide - 2 * gap) / 3, 0))) out->push_back("mode " + std::to_string(i));
                    ImGui::PopStyleColor();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kModeText[i]);
                }
                ImGui::PushFont(v.small);
                colored(kDim, kModeText[mode]);
                ImGui::PopFont();
            }
            rule(v, wide);
            act(first, row(v, first, 4, wide));
            rule(v, wide);
            if (act(second, row(v, second, 4, wide)) == 3) { g_shapes = !g_shapes; g_move = false; }
            if (g_shapes) {
                static const char* const kArea[2] = {"Walls", "Shell"};
                static const char* const kRound[3] = {"Sphere", "Cylinder", "Pyramid"};
                const int a = words(v, kArea, 2, wide, both && fits);
                if (a >= 0) out->push_back(a ? "outline hand" : "walls hand");
                const int r = words(v, kRound, 3, wide, v.ready && fits && !v.last.empty());
                const std::string size = std::to_string(g_radius);
                if (r >= 0) out->push_back(r == 0 ? "sphere hand " + size : r == 1 ? "cyl hand " + size + " " + size : "pyramid hand " + size);
                number(v, "Radius", &g_radius, 1, 16);
                ImGui::PushFont(v.small);
                colored(kDim, v.last.empty() ? "Round shapes: place a block in the middle first." : ("Round shapes: around your last block, " + v.last).c_str());
                ImGui::PopFont();
            }
            rule(v, wide);
            if (act(third, row(v, third, 4, wide)) == 3) { g_move = !g_move; g_shapes = false; }
            if (g_move) {
                static const char* const kWhat[2] = {"Blocks", "Area only"};
                static const char* const kSides[4] = {"North", "East", "South", "West"};
                static const char* const kHeight[2] = {"Up", "Down"};
                ImGui::PushStyleColor(ImGuiCol_Text, g_moveBlocks ? kOn : kWhite);
                const float half = (wide - 4 * s) / 2;
                if (ImGui::Button(kWhat[0], ImVec2(half, 0))) g_moveBlocks = true;
                ImGui::PopStyleColor();
                ImGui::SameLine(0, 4 * s);
                ImGui::PushStyleColor(ImGuiCol_Text, g_moveBlocks ? kWhite : kOn);
                if (ImGui::Button(kWhat[1], ImVec2(half, 0))) g_moveBlocks = false;
                ImGui::PopStyleColor();
                const bool can = g_moveBlocks ? blocks : both;
                const int side = words(v, kSides, 4, wide, can), up = words(v, kHeight, 2, wide, can);
                if (side >= 0 || up >= 0)
                    out->push_back((g_moveBlocks ? "move " : "shift ") + std::to_string(g_steps) + " " + (side >= 0 ? kSides[side] : kHeight[up]));
                number(v, "Steps", &g_steps, 1, 32);
            }
            rule(v, wide);
            act(fourth, row(v, fourth, 4, wide));
            rule(v, wide);
            ImGui::PushFont(v.small);
            if (v.set[0] || v.set[1]) {
                colored(kWhite, ((v.set[0] ? "1: " + v.pos[0] : std::string("1: -")) + "    " + (v.set[1] ? "2: " + v.pos[1] : std::string("2: -"))).c_str());
                if (!v.area.empty()) colored(kWhite, v.area.c_str());
            }
            if (v.copied) colored(kWhite, ("Copied: " + std::to_string(v.copied)).c_str());
            commandLine(v, wide, out);
            ImGui::PopFont();
        }
    }
    ImGui::End();
    ImGui::PopFont();
    ImGui::PopStyleColor(7);
    ImGui::PopStyleVar(7);
}

} // namespace sheet

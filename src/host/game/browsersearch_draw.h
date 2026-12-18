#pragma once
// How the search bar over the game's lists looks (browsersearch.cpp draws it, tests\bar_preview.cpp renders it over
// my screenshots): ImGui only, no game. Colours taken from the game's own list (screenshots 2026-12-17): the path row's
// dark strip and light blue text, the round silver buttons, the blue selection ring.
#include <stddef.h>

#include <algorithm>

#include "host/game/browsersearch_core.h"
#include "imgui.h"
#include "imgui_internal.h"

namespace horizon {
namespace bsdraw {

using bsearch::PixRect;

inline ImU32 rgba(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }

// A filled shape drawn by `draw` with a vertical gradient from `top` to `bottom` (the alpha of the shape stays).
template <class F>
inline void gradient(ImDrawList* dl, float y0, float y1, ImU32 top, ImU32 bottom, F draw) {
    const int v0 = dl->VtxBuffer.Size;
    draw();
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, ImVec2(0, y0), ImVec2(0, y1), top, bottom);
}

// The game's letters (gf: its list font) when there, else the fallback font.
inline void iconText(ImDrawList* dl, ImVec2 centre, float capHeight, ImU32 col, const char* s, ImFont* gf, ImFont* fallback) {
    ImFont* f = gf ? gf : (fallback ? fallback : ImGui::GetFont());
    // the game font's capitals are 22 of its 38 pixels, Horizon's about 0.7 of its size
    const float size = gf ? capHeight * 38.0f / 22.0f : capHeight / 0.7f;
    const ImVec2 ts = f->CalcTextSizeA(size, 1000.0f, 0.0f, s);
    const float capTop = gf ? size * 8.0f / 38.0f : size * 0.18f;
    dl->PushTextureID(f->ContainerAtlas->TexID); // the game font has its own texture
    dl->AddText(f, size, ImVec2(centre.x - ts.x * 0.5f, centre.y - capHeight * 0.5f - capTop), col, s);
    dl->PopTextureID();
}

// One round button like the game's (silver with a vertical sheen, dark rim), as stretched as the game's (rx across,
// r up); on: the game's blue selection ring. icon 0: A-Z, 1: newest (a clock).
inline bool roundButton(const char* id, ImVec2 c, float rx, float r, bool on, int icon, const char* tip, ImFont* gf, ImFont* fallback) {
    ImGui::SetCursorScreenPos(ImVec2(c.x - rx, c.y - r));
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(rx * 2, r * 2));
    const bool hover = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 rad(rx, r);
    dl->AddEllipseFilled(ImVec2(c.x, c.y + r * 0.08f), ImVec2(rx * 1.02f, r * 1.02f), rgba(0, 0, 0, 120), 0.0f, 48); // shadow
    gradient(dl, c.y - r, c.y + r, held ? rgba(190, 190, 192) : rgba(252, 252, 252), held ? rgba(236, 236, 238) : rgba(150, 150, 154),
             [&] { dl->AddEllipseFilled(c, rad, IM_COL32_WHITE, 0.0f, 48); });
    gradient(dl, c.y - r * 0.92f, c.y, rgba(255, 255, 255), rgba(225, 225, 228), [&] {
        dl->PathEllipticalArcTo(ImVec2(c.x, c.y + r * 0.1f), ImVec2(rx * 0.86f, r * 0.86f), 0.0f, 3.14159f * 1.08f, 3.14159f * 1.92f, 24);
        dl->PathFillConvex(rgba(255, 255, 255, hover ? 150 : 110));
    }); // the glossy top
    dl->AddEllipse(c, rad, rgba(38, 38, 40), 0.0f, 48, std::max(1.0f, r * 0.07f));
    if (on) dl->AddEllipse(c, ImVec2(rx + r * 0.06f, r * 1.06f), rgba(36, 146, 255), 0.0f, 48, std::max(2.0f, r * 0.14f));
    const ImU32 ink = rgba(46, 46, 50);
    const float lw = std::max(1.5f, r * 0.11f);
    if (icon == 0) {
        iconText(dl, ImVec2(c.x - r * 0.24f, c.y - r * 0.3f), r * 0.5f, ink, "A", gf, fallback);
        iconText(dl, ImVec2(c.x - r * 0.24f, c.y + r * 0.34f), r * 0.5f, ink, "Z", gf, fallback);
        const float ax = c.x + r * 0.4f;
        dl->AddLine(ImVec2(ax, c.y - r * 0.55f), ImVec2(ax, c.y + r * 0.3f), ink, lw);
        dl->AddTriangleFilled(ImVec2(ax - r * 0.22f, c.y + r * 0.26f), ImVec2(ax + r * 0.22f, c.y + r * 0.26f), ImVec2(ax, c.y + r * 0.6f), ink);
    } else {
        dl->AddCircle(c, r * 0.52f, ink, 32, lw);
        dl->AddLine(c, ImVec2(c.x, c.y - r * 0.34f), ink, lw);
        dl->AddLine(c, ImVec2(c.x + r * 0.26f, c.y + r * 0.08f), ink, lw);
    }
    if (hover) ImGui::SetTooltip("%s", tip);
    return clicked;
}

// A borderless window that only covers [l, r] x [t, b]: the pointer over the game around it stays the game's.
inline bool beginTight(const char* name, float l, float t, float r, float b) {
    ImGui::SetNextWindowPos(ImVec2(l, t));
    ImGui::SetNextWindowSize(ImVec2(r - l, b - t));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing |
                                   ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoScrollbar;
    const bool open = ImGui::Begin(name, nullptr, flags);
    ImGui::PopStyleVar(3);
    if (!open) ImGui::End();
    return open;
}

// The field, like the game's path row (EntryPath): a dark rounded strip, light blue text in the list's font (gf, else
// the fallback). focus: the cursor goes into it this frame.
struct FieldResult {
    bool changed = false; // the text changed (typing, Esc, the x)
    bool enter = false;   // Enter while it has the cursor
    bool escape = false;  // Esc while it has the cursor
    bool now = false;     // apply at once (Enter, the x)
};

inline FieldResult drawField(const PixRect& f, char* buf, size_t cap, bool focus, ImFont* gf, ImFont* fallback) {
    FieldResult res;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = f.h(), rad = h * 0.5f;
    dl->AddRectFilled(ImVec2(f.l, f.t + 1.0f), ImVec2(f.r, f.b + 1.5f), rgba(255, 236, 200, 70), rad); // light lower lip on the orange
    gradient(dl, f.t, f.b, rgba(18, 16, 15), rgba(58, 52, 49), [&] { dl->AddRectFilled(ImVec2(f.l, f.t), ImVec2(f.r, f.b), IM_COL32_WHITE, rad); });
    dl->AddRect(ImVec2(f.l, f.t), ImVec2(f.r, f.b), rgba(12, 10, 9, 230), rad, 0, 1.0f);
    const ImU32 soft = rgba(118, 150, 172);
    const ImVec2 mc(f.l + rad * 0.98f, f.t + h * 0.45f);
    dl->AddCircle(mc, h * 0.16f, soft, 20, std::max(1.2f, h * 0.06f));
    dl->AddLine(ImVec2(mc.x + h * 0.11f, mc.y + h * 0.11f), ImVec2(mc.x + h * 0.26f, mc.y + h * 0.26f), soft, std::max(1.5f, h * 0.075f));

    ImFont* font = gf ? gf : (fallback ? fallback : ImGui::GetFont());
    ImGui::PushFont(font);
    ImGui::SetWindowFontScale((gf ? h : h * 0.6f) / font->FontSize); // the game font: its line is the field's height, capitals centred
    const bool hasText = buf[0] != 0;
    const float textL = f.l + rad * 2.0f, textR = f.r - (hasText ? rad * 1.6f : rad * 0.7f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, rgba(126, 196, 238)); // the path text's blue
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, rgba(112, 128, 140));
    ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, rgba(36, 146, 255, 110));
    ImGui::SetCursorScreenPos(ImVec2(textL, f.t + (h - ImGui::GetFrameHeight()) * 0.5f));
    ImGui::SetNextItemWidth(textR - textL);
    if (focus) ImGui::SetKeyboardFocusHere();
    res.changed = ImGui::InputTextWithHint("##q", "Search", buf, cap, ImGuiInputTextFlags_EscapeClearsAll);
    const bool active = ImGui::IsItemActive() || ImGui::IsItemDeactivated();
    res.enter = active && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false));
    res.escape = active && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    ImGui::PopStyleColor(6);
    ImGui::PopStyleVar();
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopFont();
    if (hasText) {
        const ImVec2 xc(f.r - rad * 0.95f, (f.t + f.b) * 0.5f);
        ImGui::SetCursorScreenPos(ImVec2(xc.x - rad * 0.6f, xc.y - rad * 0.6f));
        if (ImGui::InvisibleButton("##clear", ImVec2(rad * 1.2f, rad * 1.2f))) {
            buf[0] = 0;
            res.changed = true;
            res.now = true;
        }
        const ImU32 xcol = ImGui::IsItemHovered() ? rgba(200, 230, 250) : soft;
        const float k = rad * 0.26f;
        dl->AddLine(ImVec2(xc.x - k, xc.y - k), ImVec2(xc.x + k, xc.y + k), xcol, std::max(1.5f, h * 0.07f));
        dl->AddLine(ImVec2(xc.x - k, xc.y + k), ImVec2(xc.x + k, xc.y - k), xcol, std::max(1.5f, h * 0.07f));
    }
    res.now = res.now || res.enter;
    return res;
}

} // namespace bsdraw
} // namespace horizon

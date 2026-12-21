// Where a HUD widget goes when the player has not moved it: its default place, out of the way of the areas the game's
// own display uses (speed, time, checkpoints, touch buttons). Pure: no host, no ImGui.
//
// Not connected yet. OpenTMF gets a call that reports its occupied areas; its form is not decided, so the caller turns
// it into Rects. The host places widgets today (ui-core panels.cpp, slotPlace); with no occupied area this gives exactly
// that place, so Horizon Client, which reports none, stays as it is.
#pragma once

#include <cmath>
#include <vector>

namespace ck {
namespace hud {

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
};

struct Widget {
    float defaultX = 0, defaultY = 0; // HorizonPanelDef default_x / default_y (0..1 of the screen, 0 = not given)
    float w = 0, h = 0;               // its size now, pixels
    bool moved = false;               // the player put it somewhere: it stays there
    float x = 0, y = 0;               // its place then
};

struct Screen {
    float w = 0, h = 0;
    float margin = 16; // to the screen edge (ui-core: 16 px x scale)
    float gap = 8;     // between widgets (ui-core: 8 px x scale)
};

struct Pos {
    float x = 0, y = 0;
};

inline bool overlaps(const Rect& a, const Rect& b, float pad = 0.0f) {
    return a.x < b.x + b.w + pad && b.x < a.x + a.w + pad && a.y < b.y + b.h + pad && b.y < a.y + a.h + pad;
}

// 0 / 0.5 / 1 per axis (left, centre, right; top, middle, bottom), as ui-core's slotOf.
inline Pos slotOf(float defaultX, float defaultY) {
    const float x = defaultX > 0.0f ? defaultX : 0.05f, y = defaultY > 0.0f ? defaultY : 0.15f;
    return Pos{x < 0.34f ? 0.0f : x > 0.6f ? 1.0f : 0.5f, y < 0.34f ? 0.0f : y > 0.6f ? 1.0f : 0.5f};
}

// others: the widgets already on screen. occupied: the areas of the game's own display, in the same pixels.
inline Pos placeWidget(const Widget& q, const Screen& s, const std::vector<Rect>& others, const std::vector<Rect>& occupied) {
    if (q.moved) return Pos{q.x, q.y};
    const Pos a = slotOf(q.defaultX, q.defaultY);
    const float maxX = std::fmax(0.0f, s.w - q.w), maxY = std::fmax(0.0f, s.h - q.h);
    auto inside = [](float v, float hi) { return std::fmax(0.0f, std::fmin(v, hi)); };
    // ui-core's slot: at the edge, below (bottom slots: above) the widgets already there
    Rect r{a.x == 0.0f ? s.margin : a.x == 1.0f ? s.w - s.margin - q.w : std::floor((s.w - q.w) * 0.5f),
           a.y == 0.0f ? s.margin : a.y == 1.0f ? s.h - s.margin - q.h : std::floor((s.h - q.h) * 0.5f), q.w, q.h};
    for (int tries = 0; tries < 12; tries++) {
        const Rect* hit = nullptr;
        for (const Rect& o : others)
            if (overlaps(r, o)) hit = &o;
        if (!hit) break;
        r.y = a.y == 1.0f ? hit->y - s.gap - q.h : hit->y + hit->h + s.gap;
    }
    r.x = inside(r.x, maxX);
    r.y = inside(r.y, maxY);
    const Pos slot{r.x, r.y};

    std::vector<Rect> blocks;
    for (const Rect& o : occupied)
        if (o.w > 0.0f && o.h > 0.0f) blocks.push_back(o);
    if (blocks.empty()) return slot;
    auto isFree = [&](const Rect& t, bool withOthers) {
        for (const Rect& o : blocks)
            if (overlaps(t, o)) return false;
        if (withOthers)
            for (const Rect& o : others)
                if (overlaps(t, o)) return false;
        return true;
    };
    if (isFree(r, true)) return slot;

    // The nearest free place. Candidates per axis: the slot, the screen margins and the edges of everything in the way.
    std::vector<float> xs{slot.x, inside(s.margin, maxX), inside(s.w - s.margin - q.w, maxX)};
    std::vector<float> ys{slot.y, inside(s.margin, maxY), inside(s.h - s.margin - q.h, maxY)};
    auto edges = [&](const Rect& o) {
        for (float x : {o.x - s.gap - q.w, o.x + o.w + s.gap})
            if (x >= 0.0f && x <= maxX) xs.push_back(x);
        for (float y : {o.y - s.gap - q.h, o.y + o.h + s.gap})
            if (y >= 0.0f && y <= maxY) ys.push_back(y);
    };
    for (const Rect& o : blocks) edges(o);
    for (const Rect& o : others) edges(o);
    for (const bool withOthers : {true, false}) { // rather over another widget than over the game's display
        bool found = false;
        float best = 0.0f;
        Pos out = slot;
        for (float x : xs)
            for (float y : ys) {
                if (!isFree(Rect{x, y, q.w, q.h}, withOthers)) continue;
                const float d = (x - slot.x) * (x - slot.x) + (y - slot.y) * (y - slot.y);
                if (found && d >= best) continue;
                found = true;
                best = d;
                out = Pos{x, y};
            }
        if (found) return out;
    }
    return slot; // no room at all: where it always was
}

} // namespace hud
} // namespace ck

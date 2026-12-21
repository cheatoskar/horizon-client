// plugins/client-common/hudplace.h: with no occupied area ui-core's slot places, else the nearest free place.
#include <cstdio>
#include <string>
#include <vector>

#include "hudplace.h"

using namespace ck::hud;

namespace {
int g_fail = 0, g_pass = 0;
void check(bool ok, const std::string& what) {
    (ok ? g_pass : g_fail)++;
    std::printf("  [%s] %s\n", ok ? "ok" : "FAIL", what.c_str());
}
bool at(Pos p, float x, float y) { return std::fabs(p.x - x) < 0.01f && std::fabs(p.y - y) < 0.01f; }
std::string text(Pos p) { return "(" + std::to_string(static_cast<int>(p.x)) + "," + std::to_string(static_cast<int>(p.y)) + ")"; }
Widget widget(float dx, float dy, float w, float h) {
    Widget q;
    q.defaultX = dx;
    q.defaultY = dy;
    q.w = w;
    q.h = h;
    return q;
}
bool freeOf(const Rect& r, const std::vector<Rect>& v) {
    for (const Rect& o : v)
        if (overlaps(r, o)) return false;
    return true;
}
} // namespace

int main() {
    const Screen s{1920, 1080, 16, 8};
    const std::vector<Rect> none;
    // the default places of the shipped widgets, no occupied area: as ui-core puts them
    check(at(placeWidget(widget(0.0001f, 0.32f, 320, 170), s, none, none), 16, 16), "TMX top: top left");
    check(at(placeWidget(widget(0.70f, 0.22f, 480, 260), s, none, none), 1920 - 16 - 480, 16), "Splits: top right");
    check(at(placeWidget(widget(0.44f, 0.74f, 200, 120), s, none, none), 860, 1080 - 16 - 120), "Input Display: bottom centre");
    check(at(placeWidget(widget(0.45f, 0.45f, 200, 100), s, none, none), 860, 490), "a script widget: centre");
    const Rect splits{1424, 16, 480, 260};
    check(at(placeWidget(widget(0.70f, 0.10f, 160, 60), s, {splits}, none), 1744, 284), "Checkpoints: below Splits");
    const Rect inputs{860, 944, 200, 120};
    check(at(placeWidget(widget(0.44f, 0.74f, 200, 60), s, {inputs}, none), 860, 944 - 8 - 60), "bottom slots grow upwards");
    check(at(placeWidget(widget(0.70f, 0.22f, 480, 260), s, none, {Rect{0, 0, 300, 200}, Rect{1500, 16, 0, 50}}), 1424, 16), "an area elsewhere (or empty) changes nothing");

    // moved by the player: stays, whatever is there
    Widget moved = widget(0.70f, 0.22f, 480, 260);
    moved.moved = true;
    moved.x = 100;
    moved.y = 50;
    check(at(placeWidget(moved, s, {Rect{0, 0, 900, 900}}, {Rect{0, 0, 1920, 1080}}), 100, 50), "moved by the player: untouched");

    // out of the way of the race time at the bottom centre
    const std::vector<Rect> time{Rect{760, 980, 400, 100}};
    Pos p = placeWidget(widget(0.44f, 0.74f, 200, 120), s, none, time);
    check(at(p, 860, 980 - 8 - 120), "Input Display: above the race time " + text(p));

    // a phone (20:9): pause button top left, player names and lap count top right, touch buttons below
    const Screen phone{2340, 1080, 20, 10};
    const std::vector<Rect> hudAreas{{100, 45, 125, 125},   {2120, 10, 220, 80},  {2160, 180, 180, 40}, {1930, 350, 165, 165}, {2070, 485, 215, 215},
                                     {1690, 475, 130, 130}, {1870, 635, 285, 285}, {100, 690, 265, 265}, {455, 690, 260, 260},  {1000, 1020, 340, 60}};
    std::vector<Rect> placed;
    const Widget widgets[] = {widget(0.0001f, 0.32f, 340, 175), widget(0.70f, 0.22f, 415, 262), widget(0.70f, 0.10f, 130, 50),
                              widget(0.70f, 0.14f, 130, 50),     widget(0.70f, 0.18f, 150, 50),  widget(0.44f, 0.74f, 200, 190)};
    bool clear = true, onScreen = true;
    for (const Widget& q : widgets) {
        const Pos at1 = placeWidget(q, phone, placed, hudAreas);
        const Rect r{at1.x, at1.y, q.w, q.h};
        clear &= freeOf(r, hudAreas) && freeOf(r, placed);
        onScreen &= r.x >= 0 && r.y >= 0 && r.x + r.w <= phone.w && r.y + r.h <= phone.h;
        std::printf("       %.0fx%.0f at %s\n", q.w, q.h, text(at1).c_str());
        placed.push_back(r);
    }
    check(clear, "phone: no widget over the game's display or over another widget");
    check(onScreen, "phone: every widget on the screen");
    // the same input gives the same place (no jumping from frame to frame)
    const Pos again = placeWidget(widgets[1], phone, {placed[0]}, hudAreas);
    check(at(again, placed[1].x, placed[1].y), "the same input, the same place");

    // no room next to the widgets: rather over a widget than over the game's display; no room at all: the slot
    const Screen small{400, 300, 10, 5};
    const std::vector<Rect> half{Rect{0, 0, 400, 150}};
    p = placeWidget(widget(0.05f, 0.1f, 300, 120), small, {Rect{0, 160, 400, 140}}, half);
    check(freeOf(Rect{p.x, p.y, 300, 120}, half), "no room: over a widget, not over the game's display " + text(p));
    p = placeWidget(widget(0.05f, 0.1f, 300, 120), small, none, {Rect{0, 0, 400, 300}});
    check(at(p, 10, 10), "no room at all: its slot " + text(p));

    std::printf("hudplace: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

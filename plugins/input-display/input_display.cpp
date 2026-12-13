// Input Display: steering, gas and brake as the car sees them (arrow keys, a controller, analog bars, a wheel), the
// speed and, where the game keeps them in plain fields, gear and RPM. A HUD widget with five styles, drawn without a
// window background (only the widget itself; the host shows the frame while the menu is open or in layout mode).
//
// Read only: the values come from the local player's car (client-common/gameread) by reflection member names
// (ESWC/Sunrise CSceneToyVehicle.InputSteer/InputGas/InputBrake; TMNF/TMUF CTrackManiaRace.CarSpeedDisplay and
// the car's input fields), every read guarded and checked for plausibility. Nothing is written, no input is
// touched, nothing is hooked.
// While a replay plays (Replays > View, the end-of-race replay, the replay editor): no car is driven there, so the
// inputs come from the watched ghost's recorded input events at the time the replay shows (client-common/replayinput;
// ESWC, Sunrise, Original: the replay's clock from the exe's code, client-common/legacyreplay.h, only replays with
// one ghost keep inputs).
#define HORIZON_PLUGIN_BUILD
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

#include "imgui.h"
#include "horizon_imgui.h"
#include "horizon_plugin.h"

#include "ckui.h"
#include "gameread.h"
#include "legacyreplay.h"
#include "mapident.h"
#include "replayinput.h"

namespace {

const HorizonHostApi* g_host = nullptr;
bool g_ui = false;
bool g_enabled = true;
bool g_forever = false;
ck::LiveMem g_mem;
std::unique_ptr<ck::Reader> g_reader;
std::unique_ptr<ck::ReplayWatcher> g_replay; // a watched replay's inputs (all games with reflection)
ck::IdTable g_ids;                            // the engine's id names (the replay's input action names)
bool g_idsTried = false;
// the replay search as last logged (one line per change: a replay found, its ghost found or lost, its end)
ck::ReplayWatcher::Stage g_loggedStage = ck::ReplayWatcher::Stage::None;
uintptr_t g_loggedGhost = 0;
bool g_loggedInputs = false;
ck::ReplayWatcher::NoInputs g_loggedWhy = ck::ReplayWatcher::NoInputs::Shown;

// Which path the shown replay's inputs came from, or why there are none (the next test's log tells).
void logReplayInputs(const char* from, double sec) {
    using Why = ck::ReplayWatcher::NoInputs;
    const ck::ReplayWatcher::Source& src = g_replay->source();
    // the store: on the ghost (Forever) or on the replay record (ESWC/Sunrise/Original: the ghosts' tick never reads inputs)
    const char* where = g_replay->legacy() ? "the replay record's input store" : "the ghost's input store";
    const unsigned owner = static_cast<unsigned>(src.owner);
    if (g_replay->watching()) {
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, "replay: plays (%s), ghost found at %.2f s: its inputs shown (%u events, from %s %08x +0x%x)", from,
                    sec, static_cast<unsigned>(g_replay->timeline().count), where, owner, src.offset);
        return;
    }
    switch (g_replay->noInputs()) {
    case Why::NoEvents:
        if (g_replay->legacy())
            g_host->log(g_host->plugin, HORIZON_LOG_INFO,
                        "replay: plays (%s), ghost found at %.2f s: no inputs, the replay has none (record %08x: EventsDuration %u, 1 ghost). "
                        "The game's own Autosaves never keep inputs; My Replays files (Save replay, Autosave & Login-Fix) do",
                        from, sec, owner, static_cast<unsigned>(src.duration));
        else
            g_host->log(g_host->plugin, HORIZON_LOG_INFO, "replay: plays (%s), ghost found at %.2f s: no inputs, %s %08x +0x%x is empty", from, sec, where,
                        owner, src.offset);
        break;
    case Why::ManyGhosts:
        g_host->log(g_host->plugin, HORIZON_LOG_INFO,
                    "replay: plays (%s), ghost found at %.2f s: no inputs, the replay has %d ghosts (EventsDuration %u; the game keeps inputs only "
                    "for one)",
                    from, sec, src.ghosts, static_cast<unsigned>(src.duration));
        break;
    case Why::NoNames:
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, "replay: plays (%s), ghost found at %.2f s: no inputs yet, the action names are not known", from, sec);
        break;
    default:
        g_host->log(g_host->plugin, HORIZON_LOG_INFO,
                    "replay: plays (%s), ghost found at %.2f s: no inputs, %s %08x +0x%x does not read (count %u, items %08x, capacity %u, "
                    "head %u, %u actions, %u known; EventsDuration %u)",
                    from, sec, where, owner, src.offset, static_cast<unsigned>(src.count), static_cast<unsigned>(src.items),
                    static_cast<unsigned>(src.capacity), static_cast<unsigned>(src.head), static_cast<unsigned>(src.actions),
                    static_cast<unsigned>(src.known), static_cast<unsigned>(src.duration));
        break;
    }
}

void logReplayStage() {
    using Stage = ck::ReplayWatcher::Stage;
    const Stage st = g_replay->stage();
    const uintptr_t ghost = g_replay->seenGhost();
    const bool inputs = g_replay->watching();
    const ck::ReplayWatcher::NoInputs why = g_replay->noInputs();
    if (st == g_loggedStage && ghost == g_loggedGhost && inputs == g_loggedInputs && why == g_loggedWhy) return;
    g_loggedStage = st;
    g_loggedGhost = ghost;
    g_loggedInputs = inputs;
    g_loggedWhy = why;
    const char* from = g_replay->editor() ? "replay editor" : g_replay->legacy() ? "replay" : "clip viewer";
    const double sec = g_replay->seenTime() / 1000.0;
    switch (st) {
    case Stage::None:
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, "replay: none plays");
        break;
    case Stage::ViewerDone:
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, "replay: the clip viewer is done (ViewerStatus %d): nothing shown", g_replay->viewerStatus());
        break;
    case Stage::NoGhost:
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, g_replay->legacy() ? "replay: no ghost of the replay plays: nothing shown"
                                                                         : "replay: a clip plays without a ghost (intro, MediaTracker): nothing shown");
        break;
    case Stage::Waiting:
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, "replay: ghost found (%s, at %.2f s), its time does not move: nothing shown until it does", from, sec);
        break;
    case Stage::Playing:
        logReplayInputs(from, sec);
        break;
    }
}
// a short trail of the inputs (graph style)
constexpr int kTrail = 180;

enum Style { kBars = 0, kKeys = 1, kWheel = 2, kMinimal = 3, kController = 4, kStyleCount = 5 };
// Defaults since 0.2.0: the arrow keys, no graph. Settings saved by 0.1.x keep their look (see migrateDefaults).
constexpr int kDefaultStyle = kKeys;
constexpr int kDefaultGraph = 0;

int setting(const char* k, int fallback) { return g_host->get_int(g_host->plugin, k, fallback); }
float settingF(const char* k, float fallback) { return g_host->get_float(g_host->plugin, k, fallback); }
int styleSetting() {
    const int s = setting("Style", kDefaultStyle);
    return s >= 0 && s < kStyleCount ? s : kDefaultStyle;
}
bool graphOn() { return setting("Graph", kDefaultGraph) != 0; }

// 0.1.x had Bars and the graph as defaults and wrote only what the player changed. Someone who already set
// anything keeps the old look: the old defaults are written for the keys they never touched. A fresh install
// gets the new defaults. Runs once (DefaultsV).
void migrateDefaults() {
    if (setting("DefaultsV", 0) >= 2) return;
    constexpr int kUnset = -12345;
    const char* keys[] = {"Style", "Graph", "ShowSpeed", "Mph", "Gear", "Rpm"};
    bool used = false;
    for (const char* k : keys) used = used || setting(k, kUnset) != kUnset;
    used = used || settingF("Size", -1.0f) >= 0.0f || settingF("Threshold", -1.0f) >= 0.0f;
    if (used) {
        if (setting("Style", kUnset) == kUnset) g_host->set_int(g_host->plugin, "Style", kBars);
        if (setting("Graph", kUnset) == kUnset) g_host->set_int(g_host->plugin, "Graph", 1);
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, "settings from 0.1: kept the old look (style %d, graph %d)", setting("Style", kBars),
                    setting("Graph", 1));
    }
    g_host->set_int(g_host->plugin, "DefaultsV", 2);
}

// Keyboard and pad buttons give 0 or 1. Some games drop such a value to 0 for a frame now and then, which made the
// bars flash. An axis counts as analog once it held values in between for a few frames in a row; until then it is
// drawn as on/off and held on for 100 ms after it went off (a short tap still shows, a one-frame drop does not).
struct Axis {
    int between = 0;           // frames in a row with a value between off and full
    bool analog = false;
    float held = 0.0f;         // -1 / 1 while held on
    ULONGLONG heldUntil = 0;
    float filter(float v, ULONGLONG now) {
        const float m = std::fabs(v);
        if (m > 0.05f && m < 0.95f) {
            if (++between >= 6) analog = true;
        } else {
            between = 0;
        }
        if (analog) return v;
        if (m >= 0.5f) {
            held = v > 0.0f ? 1.0f : -1.0f;
            heldUntil = now + 100;
            return held;
        }
        return now < heldUntil ? held : 0.0f;
    }
};
// What is shown: on screen, and in a video's frames (ABI 1.13, HORIZON_PANEL_VIDEO), each read and filtered on its own clock
// (the video's clock steps by a frame however slowly the export renders; the wall clock there broke the 100 ms hold).
struct Shown {
    ck::Car car;               // as read (the "Now" values, the test hook)
    ck::Car view;              // as drawn: digital inputs held steady (see Axis)
    bool inRace = false;
    bool fromReplay = false;   // what is shown comes from a watched replay
    Axis axSteer, axGas, axBrake;
    float trailSteer[kTrail] = {}, trailGas[kTrail] = {}, trailBrake[kTrail] = {};
    int trailAt = 0;
};
Shown g_screen, g_video;
Shown* g_s = &g_screen;        // the one drawn now
uint32_t g_videoSerial = 0;    // the video frame read last
int g_videoLastMs = -1;
bool pedalsAnalog() { return g_s->axGas.analog || g_s->axBrake.analog; }

std::string speedText(float kmh) {
    const bool mph = setting("Mph", 0) != 0;
    char b[32];
    snprintf(b, sizeof(b), "%d", static_cast<int>(std::lround(mph ? kmh * 0.621371f : kmh)));
    return b;
}
const char* speedUnit() { return setting("Mph", 0) ? "mph" : "km/h"; }

// The theme's corners: rounded in Exchange, square in Stadium.
float corner(float r) { return ck::look(g_host).radius > 0.0f ? r : 0.0f; }
// Steering: the theme's "ahead" blue, never the accent (green in Stadium like gas, red for TMNF in Exchange like brake);
// Classic (and an older host): the orange accent, as it always was there.
ImVec4 steerColour(const ck::Palette& p) { return ck::look(g_host).legacy ? p.accent : p.aheadGain; }

void bar(ImDrawList* dl, ImVec2 a, ImVec2 b, float fill, bool vertical, ImU32 back, ImU32 front, float r) {
    r = corner(r);
    dl->AddRectFilled(a, b, back, r);
    if (fill <= 0.001f) return;
    if (vertical) dl->AddRectFilled(ImVec2(a.x, b.y - (b.y - a.y) * fill), b, front, r);
    else dl->AddRectFilled(a, ImVec2(a.x + (b.x - a.x) * fill, b.y), front, r);
}

// The steering bar: centre line, fill from the centre to the side.
void steerBar(ImDrawList* dl, ImVec2 a, ImVec2 b, float steer, const ck::Palette& p, float r) {
    r = corner(r);
    dl->AddRectFilled(a, b, ck::u32(p.surface), r);
    const float mid = (a.x + b.x) * 0.5f;
    const float x = mid + (b.x - a.x) * 0.5f * steer;
    if (steer < -0.01f) dl->AddRectFilled(ImVec2(x, a.y), ImVec2(mid, b.y), ck::u32(steerColour(p)), r);
    if (steer > 0.01f) dl->AddRectFilled(ImVec2(mid, a.y), ImVec2(x, b.y), ck::u32(steerColour(p)), r);
    dl->AddLine(ImVec2(mid, a.y - 2), ImVec2(mid, b.y + 2), ck::u32(p.text, 0.6f), 2.0f);
}

void key(ImDrawList* dl, ImVec2 a, float size, bool on, float amount, const char* label, const ImVec4& col, const ck::Palette& p, ImFont* f) {
    const ImVec2 b(a.x + size, a.y + size);
    const float r = corner(size * 0.18f);
    dl->AddRectFilled(a, b, ck::u32(p.surface, 0.55f), r); // the key itself, see-through: no box look on the game
    if (amount > 0.01f) dl->AddRectFilled(a, b, ck::u32(col, 0.25f + 0.65f * amount), r);
    dl->AddRect(a, b, on ? ck::u32(col) : ck::u32(p.muted, 0.5f), r, 0, on ? 2.5f : 1.2f);
    const float fs = size * 0.42f;
    const ImVec2 ts = ck::textSize(f, fs, label);
    ck::text(dl, f, fs, ImVec2(a.x + (size - ts.x) * 0.5f, a.y + (size - ts.y) * 0.5f), on ? ck::u32(p.text) : ck::u32(p.muted), label);
}

float speedFont(float s, bool big) { return (big ? 40.0f : 28.0f) * s; }
// Height of speedBlock: the number and the unit line.
float speedBlockH(float s, bool big) {
    return ck::textSize(ck::font(g_host, 1), speedFont(s, big), "0").y + ck::textSize(ck::font(g_host, 0), 13.0f * s, "km/h").y;
}

void speedBlock(ImDrawList* dl, ImVec2 at, float w, const ck::Palette& p, float s, bool big) {
    ImFont* title = ck::font(g_host, 1);
    ImFont* body = ck::font(g_host, 0);
    const float fs = speedFont(s, big);
    const std::string v = g_s->view.haveSpeed ? speedText(g_s->view.speedKmh) : std::string("-");
    const ImVec2 ts = ck::textSize(title, fs, v);
    ck::text(dl, title, fs, ImVec2(at.x + (w - ts.x) * 0.5f, at.y), ck::u32(p.text), v);
    const float us = 13.0f * s;
    std::string unit = speedUnit();
    if (setting("Gear", 1) && g_s->view.haveGear) unit += "   gear " + std::to_string(g_s->view.gear);
    const ImVec2 uz = ck::textSize(body, us, unit);
    ck::text(dl, body, us, ImVec2(at.x + (w - uz.x) * 0.5f, at.y + ts.y), ck::u32(p.muted), unit);
}

void rpmArc(ImDrawList* dl, ImVec2 c, float radius, const ck::Palette& p, float s) {
    if (!(setting("Rpm", 1) && g_s->view.haveRpm)) return;
    const float maxRpm = 11000.0f;
    const float t = g_s->view.rpm / maxRpm > 1.0f ? 1.0f : g_s->view.rpm / maxRpm;
    const float a0 = 3.14159f * 0.75f, a1 = 3.14159f * 2.25f;
    dl->PathArcTo(c, radius, a0, a1, 48);
    dl->PathStroke(ck::u32(p.surface), 0, 6.0f * s);
    dl->PathArcTo(c, radius, a0, a0 + (a1 - a0) * t, 48);
    dl->PathStroke(ck::u32(t > 0.85f ? p.bad : p.accent2), 0, 6.0f * s);
}

// ---- sizes: the widget is exactly as large as what it draws (the host fits the window to it) -----------
constexpr float kPedalW = 20, kPedalH = 86, kGraphGap = 12, kGraphH = 44;  // bars
constexpr float kKey = 46, kKeyGap = 8;                                    // keys
constexpr float kWheelR = 50, kWheelArc = 12, kWheelBarW = 18, kWheelBarGap = 8; // wheel
constexpr float kTriW = 50, kTriH = 76, kPadW = 44, kPadGap = 4;           // controller

bool wheelBars() { return pedalsAnalog(); } // digital pedals: no side bars (they only blinked on and off)

ImVec2 contentSize(int style, float s) {
    const bool speed = setting("ShowSpeed", 1) != 0;
    switch (style) {
    case kKeys: {
        const float w = (kKey * 3 + kKeyGap * 2) * s;
        float h = (kKey * 2 + kKeyGap) * s;
        if (speed) h += 4.0f * s + speedBlockH(s, false);
        return ImVec2(w, h);
    }
    case kWheel: {
        float w = (kWheelR + kWheelArc) * 2.0f * s;
        if (wheelBars()) w += 2.0f * (kWheelBarW + kWheelBarGap) * s;
        float h = (kWheelR + kWheelArc) * 2.0f * s;
        if (speed) h += 6.0f * s + speedBlockH(s, false);
        return ImVec2(w, h);
    }
    case kMinimal: return ImVec2(300.0f * s, 32.0f * s);
    case kController: {
        const float w = (kTriW * 2 + kPadW + kPadGap * 2) * s;
        float h = kTriH * s;
        if (speed) h += 8.0f * s + speedBlockH(s, false);
        return ImVec2(w, h);
    }
    default: {
        const float w = (speed ? 260.0f : 160.0f) * s;
        float h = (26 + kPedalH) * s;
        if (graphOn()) h += (kGraphGap + kGraphH) * s;
        return ImVec2(w, h);
    }
    }
}

void drawBars(ImDrawList* dl, ImVec2 o, float w, const ck::Palette& p, float s) {
    const float r = 6.0f * s;
    steerBar(dl, ImVec2(o.x, o.y), ImVec2(o.x + w, o.y + 14 * s), g_s->view.steer, p, r);
    const float pedalW = kPedalW * s, pedalH = kPedalH * s, top = o.y + 26 * s;
    bar(dl, ImVec2(o.x, top), ImVec2(o.x + pedalW, top + pedalH), g_s->view.gas, true, ck::u32(p.surface), ck::u32(p.ok), r);
    bar(dl, ImVec2(o.x + w - pedalW, top), ImVec2(o.x + w, top + pedalH), g_s->view.brake, true, ck::u32(p.surface), ck::u32(p.bad), r);
    const float mid = w - 2 * pedalW - 20 * s;
    if (setting("ShowSpeed", 1)) speedBlock(dl, ImVec2(o.x + pedalW + 10 * s, top + (pedalH - speedBlockH(s, true)) * 0.5f - 0.8f * s), mid, p, s, true);
    if (graphOn()) {
        // the last three seconds: steer (blue, around the middle), gas (green) and brake (red) as lines
        const float gy = top + pedalH + kGraphGap * s, gh = kGraphH * s;
        dl->AddRectFilled(ImVec2(o.x, gy), ImVec2(o.x + w, gy + gh), ck::u32(p.surface, 0.7f), r);
        auto line = [&](const float* v, ImU32 col, bool centred) {
            ImVec2 prev;
            for (int i = 0; i < kTrail; i++) {
                const int k = (g_s->trailAt + i) % kTrail;
                const float x = o.x + w * static_cast<float>(i) / (kTrail - 1);
                const float y = centred ? gy + gh * 0.5f - v[k] * gh * 0.45f : gy + gh - 2 * s - v[k] * (gh - 4 * s);
                const ImVec2 pt(x, y);
                if (i) dl->AddLine(prev, pt, col, 1.6f * s);
                prev = pt;
            }
        };
        line(g_s->trailGas, ck::u32(p.ok, 0.9f), false);
        line(g_s->trailBrake, ck::u32(p.bad, 0.9f), false);
        line(g_s->trailSteer, ck::u32(steerColour(p)), true);
    }
}

void drawKeys(ImDrawList* dl, ImVec2 o, float w, const ck::Palette& p, float s) {
    const float th = settingF("Threshold", 0.2f);
    const float size = kKey * s, gap = kKeyGap * s;
    ImFont* f = ck::font(g_host, 1);
    const float x0 = o.x + (w - (size * 3 + gap * 2)) * 0.5f;
    key(dl, ImVec2(x0 + size + gap, o.y), size, g_s->view.gas > th, g_s->view.gas, HZ_ICON_CHEVRON_UP_U8, p.ok, p, f);
    key(dl, ImVec2(x0, o.y + size + gap), size, g_s->view.steer < -th, -g_s->view.steer, HZ_ICON_CHEVRON_LEFT_U8, steerColour(p), p, f);
    key(dl, ImVec2(x0 + size + gap, o.y + size + gap), size, g_s->view.brake > th, g_s->view.brake, HZ_ICON_CHEVRON_DOWN_U8, p.bad, p, f);
    key(dl, ImVec2(x0 + 2 * (size + gap), o.y + size + gap), size, g_s->view.steer > th, g_s->view.steer, HZ_ICON_CHEVRON_RIGHT_U8, steerColour(p), p, f);
    if (setting("ShowSpeed", 1)) speedBlock(dl, ImVec2(o.x, o.y + 2 * size + gap + 4 * s), w, p, s, false);
}

void drawWheel(ImDrawList* dl, ImVec2 o, float w, const ck::Palette& p, float s) {
    const float radius = kWheelR * s;
    const ImVec2 c(o.x + w * 0.5f, o.y + (kWheelR + kWheelArc) * s);
    rpmArc(dl, c, radius + 9 * s, p, s);
    // wheel turned by the steering (up to 90 degrees)
    const float ang = g_s->view.steer * 1.5708f;
    dl->AddCircle(c, radius, ck::u32(p.text2), 48, 7.0f * s);
    const float cs = cosf(ang), sn = sinf(ang);
    auto rot = [&](float x, float y) { return ImVec2(c.x + x * cs - y * sn, c.y + x * sn + y * cs); };
    dl->AddLine(rot(-radius, 0), rot(radius, 0), ck::u32(p.text2), 6.0f * s);
    dl->AddLine(rot(0, 0), rot(0, radius), ck::u32(p.text2), 6.0f * s);
    dl->AddCircleFilled(rot(0, -radius), 6.0f * s, ck::u32(p.accent));
    dl->AddCircleFilled(c, 12 * s, ck::u32(p.surface));
    if (wheelBars()) {
        const float pw = kWheelBarW * s, ph = 2 * radius;
        bar(dl, ImVec2(o.x, c.y - radius), ImVec2(o.x + pw, c.y - radius + ph), g_s->view.brake, true, ck::u32(p.surface), ck::u32(p.bad), 5 * s);
        bar(dl, ImVec2(o.x + w - pw, c.y - radius), ImVec2(o.x + w, c.y - radius + ph), g_s->view.gas, true, ck::u32(p.surface), ck::u32(p.ok), 5 * s);
    }
    if (setting("ShowSpeed", 1)) speedBlock(dl, ImVec2(o.x, c.y + (kWheelR + kWheelArc) * s + 6 * s), w, p, s, false);
}

void drawMinimal(ImDrawList* dl, ImVec2 o, float w, const ck::Palette& p, float s) {
    ImFont* title = ck::font(g_host, 1);
    const float h = 30 * s;
    float x = o.x;
    if (setting("ShowSpeed", 1)) {
        const std::string v = (g_s->view.haveSpeed ? speedText(g_s->view.speedKmh) : std::string("-"));
        ck::text(dl, title, 26 * s, ImVec2(x, o.y), ck::u32(p.text), v);
        x += 70 * s;
    }
    const float bw = (o.x + w - x - 16 * s) / 3.0f;
    bar(dl, ImVec2(x, o.y + 8 * s), ImVec2(x + bw, o.y + h - 6 * s), g_s->view.brake, false, ck::u32(p.surface), ck::u32(p.bad), 4 * s);
    steerBar(dl, ImVec2(x + bw + 8 * s, o.y + 8 * s), ImVec2(x + 2 * bw + 8 * s, o.y + h - 6 * s), g_s->view.steer, p, 4 * s);
    bar(dl, ImVec2(x + 2 * bw + 16 * s, o.y + 8 * s), ImVec2(x + 3 * bw + 16 * s, o.y + h - 6 * s), g_s->view.gas, false, ck::u32(p.surface), ck::u32(p.ok), 4 * s);
}

// Outline of the triangles and pedal boxes, the same everywhere so their outer edges line up.
constexpr float kEdge = 1.6f;

// A steering triangle: tip at tipX, the flat side at baseX, filled from the flat side towards the tip by amount.
// Points go clockwise on screen (Dear ImGui's anti-aliasing needs it).
void steerTriangle(ImDrawList* dl, float tipX, float baseX, float cy, float hh, float amount, const ck::Palette& p, float s) {
    const bool left = tipX < baseX;
    const ImVec2 tip(tipX, cy), top(baseX, cy - hh), bottom(baseX, cy + hh);
    if (left) dl->AddTriangleFilled(tip, top, bottom, ck::u32(p.surface, 0.85f));
    else dl->AddTriangleFilled(top, tip, bottom, ck::u32(p.surface, 0.85f));
    const float a = std::min(1.0f, std::max(0.0f, amount));
    if (a > 0.01f) {
        const ImU32 col = ck::u32(steerColour(p));
        if (a >= 0.99f) {
            if (left) dl->AddTriangleFilled(tip, top, bottom, col);
            else dl->AddTriangleFilled(top, tip, bottom, col);
        } else {
            const float xf = baseX + (tipX - baseX) * a, hf = hh * (1.0f - a);
            ImVec2 q[4];
            if (left) {
                q[0] = top; q[1] = bottom; q[2] = ImVec2(xf, cy + hf); q[3] = ImVec2(xf, cy - hf);
            } else {
                q[0] = top; q[1] = ImVec2(xf, cy - hf); q[2] = ImVec2(xf, cy + hf); q[3] = bottom;
            }
            dl->AddConvexPolyFilled(q, 4, col);
        }
    }
    const ImU32 edge = a > 0.01f ? ck::u32(steerColour(p)) : ck::u32(p.muted, 0.6f);
    if (left) dl->AddTriangle(tip, top, bottom, edge, kEdge * s);
    else dl->AddTriangle(top, tip, bottom, edge, kEdge * s);
}

// A pedal box: filled from the side facing the middle (gas grows up, brake grows down). Sharp corners like the
// steering triangles, so the top and bottom edges run straight into the triangles' corners.
void pedalBox(ImDrawList* dl, ImVec2 a, ImVec2 b, float amount, bool growsUp, const ImVec4& col, const ck::Palette& p, float s) {
    const float r = 0.0f;
    dl->AddRectFilled(a, b, ck::u32(p.surface, 0.85f), r);
    const float v = std::min(1.0f, std::max(0.0f, amount));
    if (v > 0.01f) {
        const float h = (b.y - a.y) * v;
        if (growsUp) dl->AddRectFilled(ImVec2(a.x, b.y - h), b, ck::u32(col), r);
        else dl->AddRectFilled(a, ImVec2(b.x, a.y + h), ck::u32(col), r);
    }
    dl->AddRect(a, b, v > 0.01f ? ck::u32(col) : ck::u32(p.muted, 0.6f), r, 0, kEdge * s);
}

// Controller: the classic input display. Steering triangles left and right, gas above and brake below in the middle.
void drawController(ImDrawList* dl, ImVec2 o, float w, const ck::Palette& p, float s) {
    const float tw = kTriW * s, th = kTriH * s, pw = kPadW * s, gap = kPadGap * s;
    const float total = 2 * tw + pw + 2 * gap;
    const float x0 = o.x + (w - total) * 0.5f;
    const float cy = o.y + th * 0.5f, hh = th * 0.5f;
    // The outline of a pointed corner sticks out far past its point. Cut everything at the outer edge of the boxes'
    // outline, so the triangles' corners end at the same height as the boxes.
    const float e = kEdge * 0.5f * s;
    dl->PushClipRect(ImVec2(o.x - 4 * s, o.y - e), ImVec2(o.x + w + 4 * s, o.y + th + e), true);
    steerTriangle(dl, x0, x0 + tw, cy, hh, -g_s->view.steer, p, s);
    steerTriangle(dl, x0 + total, x0 + total - tw, cy, hh, g_s->view.steer, p, s);
    const float px = x0 + tw + gap;
    pedalBox(dl, ImVec2(px, o.y), ImVec2(px + pw, cy - gap * 0.5f), g_s->view.gas, true, p.ok, p, s);
    pedalBox(dl, ImVec2(px, cy + gap * 0.5f), ImVec2(px + pw, o.y + th), g_s->view.brake, false, p.bad, p, s);
    dl->PopClipRect();
    if (setting("ShowSpeed", 1)) speedBlock(dl, ImVec2(o.x, o.y + th + 8 * s), w, p, s, false);
}

// Why nothing is shown (the menu's "Now" and the dimmed widget).
const char* whyEmpty() {
    if (g_replay && g_replay->playing()) {
        // ESWC/Sunrise/Original: a replay saved without inputs (the game's Autosaves), or one with several ghosts
        if (g_replay->legacy() && g_replay->noInputs() == ck::ReplayWatcher::NoInputs::NoEvents) return "Replay saved without inputs";
        if (g_replay->noInputs() == ck::ReplayWatcher::NoInputs::ManyGhosts) return "No inputs: several ghosts";
        return "No inputs in replay";
    }
    return g_s->inRace ? "No data" : "Waiting for race";
}

// Reads the car (or the watched replay's ghost) into what is shown now (*g_s), filtered on the clock now (ms).
void update(ULONGLONG now) {
    void* race = g_host->engine_pointer(HORIZON_ENGINE_RACE);
    g_reader->poll(g_mem, reinterpret_cast<uintptr_t>(race));
    g_s->inRace = g_reader->run().race;
    g_s->car = g_reader->car();
    // A replay that plays (watched, end of race, replay editor; ESWC/Sunrise/Original: legacyreplay.h). Its ghost's inputs are shown unless a run
    // of my own is going (my car read, race not finished): the end-of-race replay plays over the finished race.
    g_s->fromReplay = false;
    if (g_replay) {
        const uintptr_t app = reinterpret_cast<uintptr_t>(g_host->engine_pointer(HORIZON_ENGINE_APP));
        g_replay->poll(g_mem, g_ids, app);
        // the id table (the action names) is searched in the exe once, when a replay first plays; read next frame
        if (g_replay->playing() && !g_idsTried) {
            g_idsTried = true;
            const HorizonGameInfo* gi = g_host->game_info ? g_host->game_info() : nullptr;
            const size_t size = gi ? ck::imageSize(g_mem, gi->exe_base) : 0;
            const bool found = size && ck::findIdTable(g_mem, gi->exe_base, size, &g_ids);
            g_host->log(g_host->plugin, HORIZON_LOG_INFO, "replay inputs: id table %s", found ? "found" : "not found (replays show no inputs)");
            if (found) g_replay->poll(g_mem, g_ids, app); // the names known now: this frame's inputs
        }
        logReplayStage();
        const bool myRun = g_s->car.ok && g_reader->run().state != 2;
        if (g_replay->playing() && !myRun) {
            g_s->fromReplay = true;
            g_s->car = g_replay->car();
        }
    }
    g_s->view = g_s->car;
    if (g_s->car.ok) {
        g_s->view.steer = g_s->axSteer.filter(g_s->car.steer, now);
        g_s->view.gas = g_s->axGas.filter(g_s->car.gas, now);
        g_s->view.brake = g_s->axBrake.filter(g_s->car.brake, now);
    }
    g_s->trailSteer[g_s->trailAt] = g_s->car.ok ? g_s->view.steer : 0.0f;
    g_s->trailGas[g_s->trailAt] = g_s->car.ok ? g_s->view.gas : 0.0f;
    g_s->trailBrake[g_s->trailAt] = g_s->car.ok ? g_s->view.brake : 0.0f;
    g_s->trailAt = (g_s->trailAt + 1) % kTrail;
}

// What a draw shows: the screen's state, or in a video's frame (ABI 1.13) the video's own, read once per frame of it
// with the video's clock (the replay's time is the game's at that frame; the export renders slower than real time).
struct ShownScope {
    explicit ShownScope(const HorizonVideoFrame* video) {
        if (!video) {
            g_s = &g_screen;
            return;
        }
        g_s = &g_video;
        if (video->serial == g_videoSerial || !g_reader || !g_enabled) return;
        g_videoSerial = video->serial;
        // a new video (its clock went back): nothing carried over from the last one
        if (video->time_ms < 0 || video->time_ms < g_videoLastMs) g_video = Shown();
        g_videoLastMs = video->time_ms;
        update(video->time_ms >= 0 ? static_cast<ULONGLONG>(video->time_ms) : GetTickCount64());
    }
    ~ShownScope() { g_s = &g_screen; }
    ShownScope(const ShownScope&) = delete;
    ShownScope& operator=(const ShownScope&) = delete;
};

void HORIZON_CALL drawInputs(void*) {
    if (!g_ui || !g_host) return;
    HorizonImGuiFrame frame(g_host); // a video's frame: its own ImGui context (HORIZON_PANEL_VIDEO)
    const HorizonVideoFrame* video = horizon_video_frame(g_host);
    ShownScope shown(video);
    const ck::Palette p = ck::palette(g_host);
    const float s = ck::uiScale(g_host) * settingF("Size", 1.0f);
    const int style = styleSetting();
    const ImVec2 size = contentSize(style, s);
    const float w = size.x;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (!g_s->car.ok) {
        // Nothing to show: with the menu closed the widget stays empty (no box, no text over the game). With the menu
        // open it shows its shape at rest and why, so it can be found and placed.
        if (video || !(g_host->menu_open && g_host->menu_open())) return;
        g_s->view = ck::Car();
        dl->PushClipRect(o, ImVec2(o.x + size.x, o.y + size.y), true);
    }
    // "Box" (off by default): the theme's widget box behind the keys and the speed, for very bright ground
    if (setting("Box", 0)) {
        const HorizonStyle* hs = g_host->style ? g_host->style() : nullptr;
        const ImVec4 bg = HORIZON_STYLE_HAS(hs, widget_bg) ? ImVec4(hs->widget_bg.r, hs->widget_bg.g, hs->widget_bg.b, hs->widget_bg.a)
                                                           : ImVec4(p.surface.x, p.surface.y, p.surface.z, 0.6f);
        const float pad = 6.0f * s;
        dl->AddRectFilled(ImVec2(o.x - pad, o.y - pad), ImVec2(o.x + size.x + pad, o.y + size.y + pad), ck::u32(bg), corner(6.0f * s));
    }
    const unsigned int vtx0 = static_cast<unsigned int>(dl->VtxBuffer.Size);
    switch (style) {
    case kKeys: drawKeys(dl, o, w, p, s); break;
    case kWheel: drawWheel(dl, o, w, p, s); break;
    case kMinimal: drawMinimal(dl, o, w, p, s); break;
    case kController: drawController(dl, o, w, p, s); break;
    default: drawBars(dl, o, w, p, s); break;
    }
    if (!g_s->car.ok) {
        // dimmed shape, then the reason on top of it
        for (int i = static_cast<int>(vtx0); i < dl->VtxBuffer.Size; i++) {
            ImU32& c = dl->VtxBuffer[i].col;
            const unsigned a = (c >> IM_COL32_A_SHIFT) & 0xFF;
            c = (c & ~IM_COL32_A_MASK) | (static_cast<ImU32>(a * 0.35f) << IM_COL32_A_SHIFT);
        }
        const char* why = whyEmpty();
        ImFont* f = ck::font(g_host, 0);
        const float fs = 14.0f * ck::uiScale(g_host);
        const ImVec2 ts = ck::textSize(f, fs, why);
        ck::text(dl, f, fs, ImVec2(o.x + (size.x - ts.x) * 0.5f, o.y + (size.y - ts.y) * 0.5f), ck::u32(p.text2), why);
        dl->PopClipRect();
    }
}

} // namespace

extern "C" {

HORIZON_EXPORT const HorizonPluginInfo* HORIZON_CALL HorizonPlugin_Info(void) {
    static const HorizonPluginInfo info = {HORIZON_ABI,
                                           "input-display",
                                           "Input Display",
                                           "0.3.1",
                                           HORIZON_GAME_ALL,
                                           HORIZON_CAP_MENU | HORIZON_CAP_OVERLAY,
                                           HORIZON_FLAG_ONLINE_OK | HORIZON_FLAG_LIVE_TOGGLE,
                                           "cheatoskar",
                                           "Steering, gas, brake and speed on screen.",
                                           HORIZON_ABI_MINOR};
    return &info;
}

HORIZON_EXPORT int32_t HORIZON_CALL HorizonPlugin_Init(const HorizonHostApi* host) {
    if (!host || host->abi != HORIZON_ABI) return 1;
    g_host = host;
    g_enabled = true;
    g_screen = Shown();
    g_video = Shown();
    g_s = &g_screen;
    g_videoSerial = 0;
    g_videoLastMs = -1;
    g_ui = horizon_imgui_attach(host);
    g_forever = ck::isForever(host);
    migrateDefaults();
    const bool reflect = ck::liveReflectInit(host);
    std::string missing;
    const ck::Layout L = ck::resolveLayout(g_forever ? ck::Engine::Forever : ck::Engine::Legacy, &ck::liveOffset, &missing);
    g_reader.reset(new ck::Reader(L));
    host->log(host->plugin, HORIZON_LOG_INFO, "car read %s (reflection %s); %s", L.vNamed ? "by member names" : "at default offsets, checked",
              reflect ? "ready" : "not available", missing.c_str());
    g_ids = ck::IdTable();
    g_idsTried = false;
    g_replay.reset();
    g_loggedStage = ck::ReplayWatcher::Stage::None;
    g_loggedGhost = 0;
    g_loggedInputs = false;
    if (g_forever && reflect) {
        std::string rmissing;
        g_replay.reset(new ck::ReplayWatcher(ck::replayLayout(&ck::liveOffset, &rmissing)));
        host->log(host->plugin, HORIZON_LOG_INFO, "replay inputs: %s", rmissing.c_str());
    } else if (reflect) {
        // ESWC, Sunrise, Original: the replay's clock from the exe's code (client-common/legacyreplay.h)
        const HorizonGameInfo* gi = host->game_info ? host->game_info() : nullptr;
        std::string rlog;
        const ck::LegacyReplayLayout LL = gi ? ck::legacyReplayLayout(g_mem, &ck::liveOffset, gi->exe_timestamp, gi->exe_base, &rlog)
                                             : ck::LegacyReplayLayout();
        if (LL.ok) g_replay.reset(new ck::ReplayWatcher(LL));
        host->log(host->plugin, HORIZON_LOG_INFO, "replay inputs: %s", gi ? rlog.c_str() : "no game info");
    } else {
        // without the class names every readable object would pass as a clip viewer or ghost: no replay inputs
        host->log(host->plugin, HORIZON_LOG_INFO, "replay inputs: off (no engine reflection)");
    }
    if (ck::abiAtLeast(host, 2) && host->register_panel) {
        HorizonPanelDef d = {};
        d.size = sizeof(d);
        d.key = "inputs";
        d.title = "Inputs";
        d.icon = HZ_ICON_KEYBOARD;
        // no window background: only the widget itself on screen (hosts before ABI 1.5 ignore the flag); in videos by default
        // (ABI 1.13: drawn into the export's frames, the replay's inputs at each frame's time; older hosts ignore it)
        d.flags = HORIZON_PANEL_HUD | HORIZON_PANEL_NO_BACKGROUND | HORIZON_PANEL_VIDEO | HORIZON_PANEL_VIDEO_ON;
        d.draw = &drawInputs;
        d.default_x = 0.44f;
        d.default_y = 0.74f;
        host->register_panel(host->plugin, &d);
    }
    return 0;
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_Shutdown(void) {
    g_reader.reset();
    g_replay.reset();
    g_host = nullptr;
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_SetEnabled(int32_t enabled) { g_enabled = enabled != 0; }

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_DrawOverlay(void) {
    if (!g_host || !g_enabled || !g_reader) return;
    g_s = &g_screen;
    update(GetTickCount64());
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_DrawMenu(void) {
    if (!g_ui || !g_host) return;
    ck::sectionHeading(g_host, "Look", true);
    // in the order players know them; the setting keeps its old numbers
    const int order[kStyleCount] = {kKeys, kController, kBars, kWheel, kMinimal};
    const char* names[kStyleCount] = {"Bars", "Arrows", "Wheel", "Minimal", "Controller"};
    const char* shown[kStyleCount];
    for (int i = 0; i < kStyleCount; i++) shown[i] = names[order[i]];
    const int style = styleSetting();
    int pick = 0;
    for (int i = 0; i < kStyleCount; i++)
        if (order[i] == style) pick = i;
    if (ck::comboRow(g_host, "Style", &pick, shown, kStyleCount)) g_host->set_int(g_host->plugin, "Style", order[pick]);
    float size = settingF("Size", 1.0f);
    if (ck::sliderFloatRow(g_host, "Size", &size, 0.6f, 2.0f, "%.1fx")) g_host->set_float(g_host->plugin, "Size", size);
    if (style == kKeys) {
        float th = settingF("Threshold", 0.2f);
        if (ck::sliderFloatRow(g_host, "Key at", &th, 0.05f, 0.9f, "%.2f", "Stick or pedal travel that lights a key."))
            g_host->set_float(g_host->plugin, "Threshold", th);
    }
    ck::sectionHeading(g_host, "Show");
    bool speed = setting("ShowSpeed", 1) != 0, mph = setting("Mph", 0) != 0, graph = graphOn(), gear = setting("Gear", 1) != 0,
         rpm = setting("Rpm", 1) != 0;
    if (ck::switchRow(g_host, "Speed", &speed)) g_host->set_int(g_host->plugin, "ShowSpeed", speed ? 1 : 0);
    if (ck::switchRow(g_host, "mph", &mph, "Miles per hour instead of km/h.")) g_host->set_int(g_host->plugin, "Mph", mph ? 1 : 0);
    if (style == kBars && ck::switchRow(g_host, "Graph", &graph, "The last three seconds as lines.")) g_host->set_int(g_host->plugin, "Graph", graph ? 1 : 0);
    if (ck::switchRow(g_host, "Gear", &gear)) g_host->set_int(g_host->plugin, "Gear", gear ? 1 : 0);
    if (style == kWheel && ck::switchRow(g_host, "RPM", &rpm)) g_host->set_int(g_host->plugin, "Rpm", rpm ? 1 : 0);
    bool box = setting("Box", 0) != 0;
    if (ck::switchRow(g_host, "Box", &box, "A dark box behind it.")) g_host->set_int(g_host->plugin, "Box", box ? 1 : 0);
    ck::sectionHeading(g_host, "Now");
    if (g_s->car.ok) {
        char steer[16], gas[16], brake[16];
        snprintf(steer, sizeof(steer), "%+.2f", g_s->car.steer);
        snprintf(gas, sizeof(gas), "%.2f", g_s->car.gas);
        snprintf(brake, sizeof(brake), "%.2f", g_s->car.brake);
        ck::statTiles(g_host, {{"Steer", steer}, {"Gas", gas}, {"Brake", brake}});
        ck::statTiles(g_host, {{"Speed", g_s->car.haveSpeed ? speedText(g_s->car.speedKmh) : "-"},
                               {"Gear", g_s->car.haveGear ? std::to_string(g_s->car.gear) : "-"},
                               {"RPM", g_s->car.haveRpm ? std::to_string(static_cast<int>(g_s->car.rpm)) : "-"}});
        ck::note(g_host, "%s", pedalsAnalog() ? "Pedals: analog" : "Pedals: on/off");
    } else {
        ck::note(g_host, "%s", whyEmpty());
    }
    if (g_s->fromReplay && g_s->car.ok) ck::note(g_host, "From replay, %.2f s", g_replay->timeMs() / 1000.0);
    ck::note(g_host, "Read only");
}

HORIZON_EXPORT int32_t __cdecl HorizonClient_TestHook(const char* cmd, char* out, int32_t outSize) {
    if (!cmd || !g_host) return -1;
    char b[256];
    if (!strcmp(cmd, "state")) {
        snprintf(b, sizeof(b), "car=%d race=%d steer=%.2f gas=%.2f brake=%.2f speed=%d gear=%d rpm=%d replay=%d rt=%d editor=%d", g_s->car.ok ? 1 : 0,
                 g_s->inRace ? 1 : 0, g_s->car.steer, g_s->car.gas, g_s->car.brake, g_s->car.haveSpeed ? static_cast<int>(g_s->car.speedKmh) : -1,
                 g_s->car.haveGear ? g_s->car.gear : -1, g_s->car.haveRpm ? static_cast<int>(g_s->car.rpm) : -1, g_s->fromReplay ? 1 : 0,
                 g_replay ? g_replay->timeMs() : -1, g_replay && g_replay->editor() ? 1 : 0);
    } else if (!strcmp(cmd, "view")) {
        // what is drawn: digital inputs held steady, and whether the pedals count as analog
        snprintf(b, sizeof(b), "steer=%.2f gas=%.2f brake=%.2f analog=%d style=%d graph=%d", g_s->view.steer, g_s->view.gas, g_s->view.brake,
                 pedalsAnalog() ? 1 : 0, styleSetting(), graphOn() ? 1 : 0);
    } else if (!strcmp(cmd, "size")) {
        const ImVec2 sz = contentSize(styleSetting(), ck::uiScale(g_host) * settingF("Size", 1.0f));
        snprintf(b, sizeof(b), "%.0fx%.0f", sz.x, sz.y);
    } else if (!strncmp(cmd, "fake ", 5)) {
        // "fake steer gas brake speed": a car at that state, for previews (the preview never calls DrawOverlay)
        float st = 0, ga = 0, br = 0, sp = 0;
        sscanf_s(cmd + 5, "%f %f %f %f", &st, &ga, &br, &sp);
        g_s->car = ck::Car();
        g_s->car.ok = true;
        g_s->car.steer = st;
        g_s->car.gas = ga;
        g_s->car.brake = br;
        g_s->car.haveSpeed = true;
        g_s->car.speedKmh = sp;
        g_s->view = g_s->car;
        snprintf(b, sizeof(b), "ok");
    } else if (!strncmp(cmd, "style ", 6)) {
        g_host->set_int(g_host->plugin, "Style", atoi(cmd + 6));
        snprintf(b, sizeof(b), "ok");
    } else {
        return -1;
    }
    if (out && outSize > 0) strncpy_s(out, static_cast<size_t>(outSize), b, _TRUNCATE);
    return static_cast<int32_t>(strlen(b));
}

} // extern "C"

// input-display.dll in the client test host for ESWC, Sunrise, Original, TMNF and TMUF: the car's steer/gas/brake read
// from the fake world (by the default offsets, like when reflection has no member), speed/gear/RPM where the
// game has them, garbage refused, no race, every style drawn. The plugin never writes: the test checks the
// fake car's memory is unchanged afterwards. TMNF/TMUF once more with the engine reflection as in the game (the car's
// classes without a name) and the car above 2 GB. TMNF/TMUF with a replay playing (watched, end of race, replay editor):
// the ghost's recorded inputs at the replay's time, the followed ghost, my own run first; and the timeline with the
// game's input rule on its own (client-common/replayinput).
//   input_display_fakehost.exe <input-display.dll> [games]
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "client_host.h"
#include "imgui.h"
#include "legacyreplay.h"
#include "replayinput.h"

namespace {
int g_fail = 0;
void check(bool ok, const std::string& what) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) g_fail++;
}
typedef int32_t(__cdecl* HookFn)(const char*, char*, int32_t);
HorizonPlugin_InitFn g_init;
HorizonPlugin_ShutdownFn g_shutdown;
HorizonPlugin_DrawOverlayFn g_overlay;
HorizonPlugin_DrawMenuFn g_menu;
HookFn g_hook;

std::string state() {
    char out[256] = {};
    g_hook("state", out, sizeof(out));
    return out;
}
void frame() {
    ImGui::NewFrame();
    g_overlay();
    ImGui::Begin("w");
    g_menu();
    for (const chost::Panel& p : chost::panels) p.draw(p.user);
    ImGui::End();
    ImGui::EndFrame();
    chost::endFrame();
}

void runGame(uint32_t game, const char* name) {
    printf("===== input-display, game %s\n", name);
    char exe[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string root = exe;
    root.resize(root.find_last_of('\\') + 1);
    root += std::string("inp-") + name + "\\";
    chost::setup(game, root, "input-display");
    const bool forever = (game & HORIZON_GAME_FOREVER) != 0;
    chost::buildWorld(forever, "UidOfTheTestMap000000000aB", L"Test");
    const HorizonHostApi api = chost::api();
    check(g_init(&api) == 0, "Init returns 0");
    check(chost::panels.size() == 1 && (chost::panels[0].flags & HORIZON_PANEL_HUD), "one HUD panel");
    check(!chost::panels.empty() && (chost::panels[0].flags & HORIZON_PANEL_NO_BACKGROUND), "the widget asks for no window background");
    {
        char v[256] = {};
        g_hook("view", v, sizeof(v));
        check(strstr(v, "style=1 graph=0") != nullptr, std::string("new install: arrow keys, no graph: ") + v);
    }
    chost::setRun(1, 3000, {});
    chost::setCar(-0.75f, 1.0f, 0.0f, 187, 4, 7300.0f);
    std::vector<unsigned char> before(0x800);
    memcpy(before.data(), reinterpret_cast<const void*>(chost::world.vehicle), before.size());
    frame();
    std::string s = state();
    check(s.find("car=1") == 0 && s.find("steer=-0.75") != std::string::npos && s.find("gas=1.00") != std::string::npos, "inputs read: " + s);
    if (forever) check(s.find("speed=187") != std::string::npos && s.find("gear=4") != std::string::npos && s.find("rpm=7300") != std::string::npos,
                       "speed, gear, RPM on Forever");
    else check(s.find("speed=-1") != std::string::npos && s.find("gear=-1") != std::string::npos, "no speed/gear fields on ESWC/Sunrise (shown as not available)");
    for (int style = 0; style < 5; style++) {
        char cmd[16];
        snprintf(cmd, sizeof(cmd), "style %d", style);
        g_hook(cmd, nullptr, 0);
        frame();
        char sz[64] = {};
        g_hook("size", sz, sizeof(sz));
        int w = 0, h = 0;
        check(sscanf_s(sz, "%dx%d", &w, &h) == 2 && w > 40 && w <= 320 && h > 20 && h <= 240,
              std::string("style ") + std::to_string(style) + " fits its drawing: " + sz);
    }
    check(memcmp(before.data(), reinterpret_cast<const void*>(chost::world.vehicle), before.size()) == 0, "the car's memory is untouched");
    // keyboard: gas 1 that drops to 0 for single frames is drawn steady on (no flashing); an analog pedal shows as it is
    chost::setCar(0.0f, 1.0f, 0.0f, 120, 3, 5000.0f);
    frame();
    chost::setCar(0.0f, 0.0f, 0.0f, 120, 3, 5000.0f);
    frame();
    {
        char v[256] = {};
        g_hook("view", v, sizeof(v));
        check(strstr(v, "gas=1.00") != nullptr && strstr(v, "analog=0") != nullptr, std::string("digital gas held through a one-frame drop: ") + v);
    }
    for (int i = 0; i < 8; i++) {
        chost::setCar(0.0f, 0.4f + 0.02f * static_cast<float>(i), 0.0f, 120, 3, 5000.0f);
        frame();
    }
    {
        char v[256] = {};
        g_hook("view", v, sizeof(v));
        check(strstr(v, "analog=1") != nullptr && strstr(v, "gas=0.54") != nullptr, std::string("analog gas shown as it is: ") + v);
    }
    chost::setCar(0.1f, 5.0f, 0.0f, 100, 2, 3000.0f); // gas 5.0: an offset that is wrong in this exe
    frame();
    check(state().find("car=0") == 0, "implausible values refused");
    chost::clearRace();
    frame();
    check(state().find("race=0") != std::string::npos, "no race: nothing read");
    chost::online = true; // online-ok: still shown
    chost::buildWorld(forever, "UidOfTheTestMap000000000aB", L"Test");
    chost::setCar(0.3f, 0.0f, 1.0f, 50, 1, 2000.0f);
    frame();
    check(state().find("car=1") == 0 && state().find("brake=1.00") != std::string::npos, "shown online too");
    g_shutdown();
}

// TMNF/TMUF with the engine reflection there, as in the game: the car's classes CSceneVehicleCar and CSceneVehicle are
// registered WITHOUT a name, so a check by name never finds the car ("No car data" while driving, Horizon Client
// 0.3.0-rc.1 on TMLoader 2.12.0). The local player through race players[0] (no target player info), then the car
// at the top of the address space (TMLoader's exe is large address aware).
void runForeverReflection(uint32_t game, const char* name) {
    printf("===== input-display, game %s, engine reflection with the unnamed car classes\n", name);
    char exe[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string root = exe;
    root.resize(root.find_last_of('\\') + 1);
    root += std::string("inp-") + name + "-reflect\\";
    chost::setup(game, root, "input-display");
    chost::online = false;
    chost::buildWorld(true, "UidOfTheTestMap000000000aB", L"Test");
    chost::setReflection(true);
    const HorizonHostApi api = chost::api();
    check(g_init(&api) == 0, "Init returns 0");
    check(chost::logs.find("reflection ready") != std::string::npos, "the plugin sees the engine reflection");
    chost::setTargetInfo(false);
    chost::setRun(1, 4200, {});
    chost::setCar(0.5f, 1.0f, 0.0f, 212, 3, 6100.0f);
    frame();
    std::string s = state();
    check(s.find("car=1 race=1") == 0 && s.find("steer=0.50") != std::string::npos && s.find("gas=1.00") != std::string::npos,
          "car found by class id (players[0] path): " + s);
    chost::setTargetInfo(true);
    chost::setCar(-1.0f, 0.0f, 1.0f, 90, 2, 4000.0f);
    frame();
    s = state();
    check(s.find("car=1 race=1") == 0 && s.find("steer=-1.00") != std::string::npos && s.find("brake=1.00") != std::string::npos,
          "car found by class id (target player path): " + s);
    const uintptr_t high = chost::moveCarHigh();
    chost::setCar(0.25f, 1.0f, 0.0f, 300, 5, 9000.0f);
    std::vector<unsigned char> before(0x800);
    memcpy(before.data(), reinterpret_cast<const void*>(chost::world.vehicle), before.size());
    frame();
    s = state();
    if (high >= 0x80000000u)
        check(s.find("car=1") == 0 && s.find("steer=0.25") != std::string::npos, "car above 2 GB read: " + s);
    else
        printf("SKIP  car above 2 GB (no memory there, %08x)\n", static_cast<unsigned>(high));
    check(memcmp(before.data(), reinterpret_cast<const void*>(chost::world.vehicle), before.size()) == 0, "the car's memory is untouched");
    g_shutdown();
    chost::setReflection(false);
}
// ---- watched replays (TMNF/TMUF): the ghost's recorded inputs at the time the replay shows
using chost::FakeInput;

// Events as my replays store them (names and markers as in "[FUA] Mini 50": Steer at +-65536 and in between,
// Accelerate/Brake as keys, start press at 100000, finish 16.53), times as stored.
const std::vector<FakeInput> kTas = {{100000, "_FakeIsRaceRunning", 1}, {100010, "Accelerate", 1}, {101290, "Steer", 65536},
                                     {101590, "Steer", 29371},           {101630, "Steer", 0},         {101900, "Steer", -65536},
                                     {105770, "Brake", 1},               {106570, "Brake", 0},         {106650, "Accelerate", 0},
                                     {106860, "Accelerate", 1},          {116530, "_FakeFinishLine", 1}};

// Events with names to a timeline, the names as action indices like the game's store.
ck::InputTimeline timeline(const std::vector<FakeInput>& in) {
    std::vector<std::string> names;
    std::vector<ck::InputKind> kinds;
    std::vector<ck::RawEvent> r;
    for (const FakeInput& e : in) {
        size_t a = 0;
        while (a < names.size() && names[a] != e.name) a++;
        if (a == names.size()) {
            names.push_back(e.name);
            kinds.push_back(ck::inputKind(e.name));
        }
        r.push_back({e.time, (static_cast<uint32_t>(e.value) & 0xffffffu) | (static_cast<uint32_t>(a) << 24)});
    }
    ck::InputTimeline t;
    ck::makeTimeline(r, kinds, &t);
    return t;
}
std::string at(const ck::InputTimeline& t, int ms) {
    float s = 0, g = 0, b = 0;
    const bool ok = ck::inputsAt(t, ms, &s, &g, &b);
    char out[96];
    snprintf(out, sizeof(out), "%s steer=%.2f gas=%.2f brake=%.2f", ok ? "ok" : "none", s, g, b);
    return out;
}

// The timeline and the game's rule, without the plugin.
void testTimeline() {
    printf("===== replay inputs: timeline and the game's input rule\n");
    const ck::InputTimeline t = timeline(kTas);
    check(t.count == kTas.size() && t.of(ck::InputKind::Accelerate).size() == 3 && t.of(ck::InputKind::Accelerate)[0].timeMs == 10 &&
              t.finishMs == 16530 && t.analogSteer,
          "race times from the start marker, finish 16.53");
    check(at(t, 0) == "ok steer=0.00 gas=0.00 brake=0.00", "at the start nothing is pressed yet: " + at(t, 0));
    check(at(t, 500) == "ok steer=0.00 gas=1.00 brake=0.00", "gas from 10 ms: " + at(t, 500));
    check(at(t, 1300) == "ok steer=-1.00 gas=1.00 brake=0.00", "Steer +65536 is full left (-1): " + at(t, 1300));
    check(at(t, 1600) == "ok steer=-0.45 gas=1.00 brake=0.00", "analog steer as it is (29371 -> -0.45): " + at(t, 1600));
    check(at(t, 2000) == "ok steer=1.00 gas=1.00 brake=0.00", "Steer -65536 is full right: " + at(t, 2000));
    check(at(t, 6000) == "ok steer=1.00 gas=1.00 brake=1.00", "brake with gas held: " + at(t, 6000));
    check(at(t, 6700) == "ok steer=1.00 gas=0.00 brake=0.00", "both released: " + at(t, 6700));
    check(at(t, 7000) == "ok steer=1.00 gas=1.00 brake=0.00", "gas again: " + at(t, 7000));
    check(at(t, -500) == "ok steer=0.00 gas=0.00 brake=0.00", "before the start: nothing");
    check(at(ck::InputTimeline(), 100).find("none") == 0, "no events: no inputs");
    // respawns (WR Hunter in replays): presses of "Respawn" up to the time; a replay without the action: unknown
    check(ck::respawnsAt(t, 99999, nullptr) == -1, "no Respawn action in the replay: respawns unknown");
    {
        const ck::InputTimeline r = timeline({{100000, "_FakeIsRaceRunning", 1}, {100010, "Accelerate", 1}, {103200, "Respawn", 1},
                                              {103300, "Respawn", 0}, {108000, "Respawn", 1}, {108050, "Respawn", 0}});
        std::vector<int> times;
        check(r.respawnKnown && ck::respawnsAt(r, 3000, &times) == 0 && times.empty(), "before the first respawn: 0");
        check(ck::respawnsAt(r, 3200, &times) == 1 && times.size() == 1 && times[0] == 3200, "the press counts at its time (3.2 s)");
        check(ck::respawnsAt(r, 7999, nullptr) == 1 && ck::respawnsAt(r, 9000, &times) == 2 && times[1] == 8000, "the second at 8.0 s; releases don't count");
        check(ck::respawnsAt(r, -100, nullptr) == 0, "before the start: 0");
        check(at(r, 3250) == "ok steer=0.00 gas=1.00 brake=0.00", "Respawn changes no control: " + at(r, 3250));
    }
    // TMInterface's scripted runs: the clock 0xffff later, the marker on a x5 ms
    const ck::InputTimeline s = timeline({{165535, "_FakeIsRaceRunning", 1}, {165545, "Accelerate", 1}, {166545, "SteerLeft", 1}});
    check(at(s, 1100) == "ok steer=-1.00 gas=1.00 brake=0.00", "TMInterface clock offset taken from the start marker: " + at(s, 1100));
    // the newer of keys and axis wins
    const ck::InputTimeline m = timeline({{100000, "_FakeIsRaceRunning", 1},
                                                      {100100, "SteerLeft", 1},
                                                      {100200, "Steer", -32768},
                                                      {100300, "SteerLeft", 0},
                                                      {100400, "Gas", 32768},
                                                      {100500, "Gas", -32768},
                                                      {100600, "Gas", 13107},
                                                      {100700, "Brake", 1}});
    check(at(m, 150) == "ok steer=-1.00 gas=0.00 brake=0.00", "steer key: " + at(m, 150));
    check(at(m, 250) == "ok steer=0.50 gas=0.00 brake=0.00", "the newer analog steer wins over the held key: " + at(m, 250));
    check(at(m, 350) == "ok steer=0.00 gas=0.00 brake=0.00", "key released after it: the key's state (off) wins: " + at(m, 350));
    check(at(m, 450) == "ok steer=0.00 gas=1.00 brake=0.00", "analog gas 0.5 is full gas (game: from 0.3): " + at(m, 450));
    check(at(m, 550) == "ok steer=0.00 gas=0.00 brake=1.00", "analog gas -0.5 is full brake: " + at(m, 550));
    check(at(m, 650) == "ok steer=0.00 gas=0.00 brake=0.00", "analog gas 0.2 is nothing: " + at(m, 650));
    check(at(m, 750) == "ok steer=0.00 gas=0.00 brake=1.00", "brake key after the axis: " + at(m, 750));
    // names TMNF/TMUF do not know (later games'): ignored like the game ignores them
    const ck::InputTimeline inv =
        timeline({{100000, "_FakeDontInverseAxis", 1}, {100000, "_FakeIsRaceRunning", 1}, {100100, "Steer", 65536}, {100100, "Gas", -65536}});
    check(at(inv, 200) == "ok steer=-1.00 gas=0.00 brake=1.00", "_FakeDontInverseAxis is not a TMNF/TMUF action, nothing turned: " + at(inv, 200));
    const ck::InputTimeline real =
        timeline({{100000, "_FakeIsRaceRunning", 1}, {100100, "AccelerateReal", 0x10000}, {100200, "AccelerateReal", 0}});
    check(real.count == 1 && at(real, 150) == "ok steer=0.00 gas=0.00 brake=0.00", "AccelerateReal is not a TMNF/TMUF action: " + at(real, 150));
    // many events: the lookup by binary search gives the same as the rule on the last events
    std::vector<FakeInput> many = {{100000, "_FakeIsRaceRunning", 1}};
    for (uint32_t i = 1; i <= 200000; i++) many.push_back({100000 + i * 10, "Steer", (i % 2) ? 65536 : -65536});
    many.push_back({100000 + 1000005, "SteerLeft", 1});
    const ck::InputTimeline big = timeline(many);
    check(big.count == many.size() && at(big, 999995) == "ok steer=-1.00 gas=0.00 brake=0.00" && at(big, 1000001) == "ok steer=1.00 gas=0.00 brake=0.00" &&
              at(big, 1000005) == "ok steer=-1.00 gas=0.00 brake=0.00" && at(big, 2000000) == "ok steer=1.00 gas=0.00 brake=0.00",
          "200000 events, binary search per kind: " + at(big, 999995) + " / " + at(big, 1000005));
    // two events of one action in the same ms (released and pressed again): the newer one is in force
    const ck::InputTimeline same = timeline({{100000, "_FakeIsRaceRunning", 1}, {100100, "Accelerate", 1}, {100500, "Accelerate", 0},
                                             {100500, "Accelerate", 1}, {100700, "SteerLeft", 1}, {100700, "SteerLeft", 0}});
    check(at(same, 600) == "ok steer=0.00 gas=1.00 brake=0.00" && at(same, 800) == "ok steer=0.00 gas=1.00 brake=0.00",
          "same time: the newer event wins: " + at(same, 600) + " / " + at(same, 800));
}

std::string stateAfter(int ms) {
    chost::setReplayTime(ms);
    frame();
    return state();
}
// A replay starts (its ghosts' time at 0, one frame there; the viewer counts once the time moves).
void play(const std::vector<std::vector<FakeInput>>& ghosts, bool editor, int followed) {
    chost::setReplay(ghosts, editor, followed);
    frame();
}
// The objects of the replay that plays in the app's clip viewer.
uintptr_t at32(uintptr_t a) { return *reinterpret_cast<const uint32_t*>(a); }
uintptr_t viewerObj() { return at32(chost::world.app + 0x1c8); }
uintptr_t clipObj() { return at32(viewerObj() + 0x30); }
uintptr_t ghostObj(int i) { return at32(at32(at32(clipObj() + 0x9c) + 4u * static_cast<uintptr_t>(i)) + 0x30); }
void poke(uintptr_t a, uint32_t v) { memcpy(reinterpret_cast<void*>(a), &v, 4); }

// The plugin with a replay playing in the fake game (TMNF/TMUF).
void runReplay(uint32_t game, const char* name) {
    printf("===== input-display, game %s, a watched replay\n", name);
    char exe[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string root = exe;
    root.resize(root.find_last_of('\\') + 1);
    root += std::string("inp-") + name + "-replay\\";
    chost::setup(game, root, "input-display");
    chost::buildWorld(true, "UidOfTheTestMap000000000aB", L"Test");
    // without the engine reflection every readable object would pass as a viewer or ghost: replay inputs stay off
    {
        const HorizonHostApi api = chost::api();
        check(g_init(&api) == 0, "Init returns 0 (no reflection)");
        check(chost::logs.find("replay inputs: off (no engine reflection)") != std::string::npos, "no reflection: replay inputs off");
        chost::clearRace();
        play({kTas}, false, 0);
        const std::string s = stateAfter(1300);
        check(s.find("car=0") == 0 && s.find("replay=0") != std::string::npos, "no reflection: a replay shows nothing: " + s);
        chost::clearReplay();
        g_shutdown();
        chost::buildWorld(true, "UidOfTheTestMap000000000aB", L"Test");
    }
    chost::setReflection(true);
    const HorizonHostApi api = chost::api();
    check(g_init(&api) == 0, "Init returns 0");
    chost::clearRace(); // Replays > View: no race
    frame();
    check(state().find("car=0 race=0") == 0 && state().find("replay=0") != std::string::npos, "menu, no replay: nothing");
    check(chost::logs.find("id table") == std::string::npos, "no replay yet: the exe is not searched for the id table");
    play({kTas}, false, 0);
    std::string s = state();
    check(s.find("car=0") == 0 && s.find("replay=0") != std::string::npos, "the viewer's first frame (time not moved yet): nothing: " + s);
    s = stateAfter(1300);
    check(s.find("car=1") == 0 && s.find("replay=1 rt=1300 editor=0") != std::string::npos && s.find("steer=-1.00 gas=1.00") != std::string::npos,
          "watched replay: the ghost's inputs at its time: " + s);
    check(chost::logs.find("replay inputs: id table found") != std::string::npos, "the id table is found for the action names");
    check(chost::logs.find("replay: ghost found (clip viewer, at 0.00 s), its time does not move") != std::string::npos,
          "logged: the viewer's ghost found before its time moved");
    check(chost::logs.find("replay: plays (clip viewer), ghost found at 1.30 s: its inputs shown (") != std::string::npos,
          "logged: the replay plays, its inputs shown");
    check(chost::logs.find("events, from the ghost's input store ") != std::string::npos && chost::logs.find(" +0x110)") != std::string::npos,
          "logged: the inputs' path (the ghost's store at +0x110)");
    s = stateAfter(6000);
    check(s.find("steer=1.00 gas=1.00 brake=1.00") != std::string::npos, "later in the replay: " + s);
    s = stateAfter(1300); // the replay editor's clock goes back too
    check(s.find("steer=-1.00 gas=1.00 brake=0.00") != std::string::npos, "back in time: " + s);
    s = stateAfter(0);
    check(s.find("car=1") == 0 && s.find("steer=0.00 gas=0.00 brake=0.00") != std::string::npos, "at the start: shown, nothing pressed: " + s);
    {
        char v[256] = {};
        stateAfter(1300);
        g_hook("view", v, sizeof(v));
        check(strstr(v, "steer=-1.00 gas=1.00") != nullptr, std::string("drawn: ") + v);
    }
    // two ghosts: the one the cameras follow
    const std::vector<FakeInput> right = {{100000, "_FakeIsRaceRunning", 1}, {100100, "SteerRight", 1}};
    play({kTas, right}, false, 1);
    s = stateAfter(1300);
    check(s.find("steer=1.00 gas=0.00") != std::string::npos, "the followed ghost (2nd of 2): " + s);
    play({kTas, right}, false, 0);
    s = stateAfter(1300);
    check(s.find("steer=-1.00 gas=1.00") != std::string::npos, "the followed ghost (1st of 2): " + s);
    play({{}, right}, false, -1);
    s = stateAfter(1300);
    check(s.find("steer=1.00") != std::string::npos, "no followed car: the first ghost with inputs: " + s);
    // a ghost without inputs (older replays): said so
    play({{}}, false, 0);
    s = stateAfter(1300);
    check(s.find("car=0") == 0 && s.find("replay=1") != std::string::npos, "a replay without inputs shows nothing: " + s);
    check(chost::logs.find("ghost found at 1.30 s: no inputs, the ghost's input store ") != std::string::npos &&
              chost::logs.find("+0x110 is empty") != std::string::npos,
          "logged: the ghost's store is empty");
    // the replay editor
    play({kTas}, true, 0);
    s = stateAfter(2000);
    check(s.find("car=1") == 0 && s.find("editor=1") != std::string::npos && s.find("steer=1.00 gas=1.00") != std::string::npos,
          "replay editor: " + s);
    // my own run goes first; the end-of-race replay plays over a finished race
    play({kTas}, false, 0);
    chost::setRun(1, 3000, {});
    chost::setCar(0.2f, 0.0f, 1.0f, 100, 2, 3000.0f);
    s = stateAfter(1300);
    check(s.find("car=1 race=1") == 0 && s.find("steer=0.20") != std::string::npos && s.find("replay=0") != std::string::npos,
          "driving: my car, not the replay: " + s);
    chost::setRun(2, 16530, {16530});
    s = stateAfter(1300);
    check(s.find("replay=1") != std::string::npos && s.find("steer=-1.00 gas=1.00") != std::string::npos, "finished, its replay plays: " + s);
    // nothing written: the ghost and its input store as they were
    std::vector<unsigned char> before(0x200);
    const uintptr_t viewer = *reinterpret_cast<const uint32_t*>(chost::world.app + 0x1c8);
    const uintptr_t clip = *reinterpret_cast<const uint32_t*>(viewer + 0x30);
    const uintptr_t block = **reinterpret_cast<const uint32_t* const*>(clip + 0x9c);
    const uintptr_t ghost = *reinterpret_cast<const uint32_t*>(block + 0x30);
    memcpy(before.data(), reinterpret_cast<const void*>(ghost), before.size());
    for (int i = 0; i < 5; i++) frame();
    check(memcmp(before.data(), reinterpret_cast<const void*>(ghost), before.size()) == 0, "the ghost's memory is untouched");
    chost::clearReplay();
    chost::clearRace();
    s = stateAfter(1300);
    check(s.find("car=0") == 0 && s.find("replay=0") != std::string::npos, "replay over: nothing: " + s);
    check(chost::logs.find("replay: none plays") != std::string::npos, "logged: the replay is over");
    // the viewer done (ViewerStatus not 0, TMNF's SetViewerStatus) but not released yet: nothing
    play({kTas}, false, 0);
    s = stateAfter(1300);
    check(s.find("replay=1") != std::string::npos, "viewer playing (ViewerStatus 0): " + s);
    poke(viewerObj() + 0x28, 1);
    s = stateAfter(1400);
    check(s.find("car=0") == 0 && s.find("replay=0") != std::string::npos, "ViewerStatus 1 (done): nothing: " + s);
    check(chost::logs.find("replay: the clip viewer is done (ViewerStatus 1): nothing shown") != std::string::npos, "logged: the viewer is done");
    // a viewer left set with its time standing still (a menu over it): nothing after a while, again once it moves
    poke(viewerObj() + 0x28, 0);
    s = stateAfter(1500);
    check(s.find("replay=0") != std::string::npos, "viewer back: not before its time moved: " + s);
    s = stateAfter(1550);
    check(s.find("replay=1") != std::string::npos, "viewer again: " + s);
    for (int i = 0; i < ck::ReplayWatcher::kStillPolls + 2; i++) frame();
    s = state();
    check(s.find("car=0") == 0 && s.find("replay=0") != std::string::npos, "time stood still: nothing (no frozen inputs): " + s);
    s = stateAfter(1600);
    check(s.find("replay=1 rt=1600") != std::string::npos, "time moves again: shown: " + s);
    // the replay editor standing still (paused): still shown
    play({kTas}, true, 0);
    s = stateAfter(2000);
    for (int i = 0; i < ck::ReplayWatcher::kStillPolls + 2; i++) frame();
    s = state();
    check(s.find("car=1") == 0 && s.find("editor=1") != std::string::npos, "paused replay editor: shown: " + s);
    // a clip without a ghost (the map editor's MediaTracker, an intro): hidden, not "No inputs in replay"
    play({}, true, -1);
    s = stateAfter(500);
    check(s.find("car=0") == 0 && s.find("replay=0") != std::string::npos, "clip without a ghost: nothing: " + s);
    check(chost::logs.find("replay: a clip plays without a ghost") != std::string::npos, "logged: a clip without a ghost");
    // the replay's own driver (LocalPlayerGhost) only when it is one of the clip's ghosts
    play({kTas, right}, false, -1);
    poke(clipObj() + 0x60, static_cast<uint32_t>(ghostObj(1)));
    s = stateAfter(1300);
    check(s.find("steer=1.00 gas=0.00") != std::string::npos, "LocalPlayerGhost, a ghost of the clip: taken: " + s);
    std::vector<unsigned char> copy(0x200);
    memcpy(copy.data(), reinterpret_cast<const void*>(ghostObj(1)), copy.size()); // a ghost with inputs, not in the clip
    play({kTas}, false, -1);
    poke(clipObj() + 0x60, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(copy.data())));
    s = stateAfter(1300);
    check(s.find("steer=-1.00 gas=1.00") != std::string::npos, "LocalPlayerGhost not in the clip (its time is not kept): the clip's ghost: " + s);
    // a read that failed is tried again (the store's names not there yet, then there)
    play({kTas}, false, 0);
    const uintptr_t store = ghostObj(0) + 0x110;
    const uint32_t nIds = static_cast<uint32_t>(at32(store + 0x2c));
    poke(store + 0x2c, 0);
    s = stateAfter(1300);
    check(s.find("car=0") == 0 && s.find("replay=1") != std::string::npos, "inputs not readable: none: " + s);
    check(chost::logs.find("+0x110 does not read (count ") != std::string::npos && chost::logs.find(", 0 actions, 0 known;") != std::string::npos,
          "logged: the store does not read, with its header");
    poke(store + 0x2c, nIds);
    for (int i = 0; i < ck::ReplayWatcher::kRetryPolls + 2; i++) s = stateAfter(1301 + i);
    check(s.find("car=1") == 0 && s.find("steer=-1.00 gas=1.00") != std::string::npos, "read again after a failure: " + s);
    // the game's ring holds the newest first: of two events in the same ms the newer one is in force
    play({{{100000, "_FakeIsRaceRunning", 1}, {100100, "Accelerate", 1}, {100500, "Accelerate", 0}, {100500, "Accelerate", 1}}}, false, 0);
    s = stateAfter(600);
    check(s.find("car=1") == 0 && s.find("gas=1.00") != std::string::npos, "ring, same time: the newer event wins: " + s);
    chost::clearReplay();
    g_shutdown();
    chost::setReflection(false);
}

// ---- ESWC, Sunrise, Original: the replay clock (client-common/legacyreplay.h) on fake memory laid out as in the exes
struct LegacyMem : ck::Mem {
    std::map<uintptr_t, uint8_t> bytes;
    std::map<uintptr_t, std::string> cls;
    bool read(uintptr_t a, void* out, size_t n) override {
        for (size_t i = 0; i < n; i++) {
            auto it = bytes.find(a + i);
            if (it == bytes.end()) return false;
            static_cast<uint8_t*>(out)[i] = it->second;
        }
        return true;
    }
    bool isKind(uintptr_t o, const char* c) override {
        auto it = cls.find(o);
        return it != cls.end() && it->second == c;
    }
    void put(uintptr_t a, const void* p, size_t n) {
        for (size_t i = 0; i < n; i++) bytes[a + i] = static_cast<const uint8_t*>(p)[i];
    }
    void u32(uintptr_t a, uint32_t v) { put(a, &v, 4); }
};

// ESWC 1.80's members (reflection), as the game's tables give them
int eswcOffset(const char* c, const char* m) {
    const std::string k = std::string(c) + "." + m;
    if (k == "CGameGhost.ReplayMobil") return 0x64;
    if (k == "CConstructionGhost.RaceTime") return 0xcc;
    if (k == "CConstructionGame.ReplayRecord") return 0x144;
    if (k == "CConstructionReplayRecord.Ghosts") return 0x48;
    if (k == "CConstructionReplayRecord.EventsDuration") return 0x6c;
    if (k == "CTrackMania.Editor") return 0x1d0;
    if (k == "CConstructionEditorReplay.GhostRefIndex") return 0x13c;
    return -1;
}

// ESWC's replay tick (0x009e3140) as in the exe, and its "now" accessor (0x00718230)
const uint8_t kEswcTick[0x24] = {0x56, 0x8b, 0xf1, 0x8b, 0x0d, 0xa8, 0x61, 0xc9, 0x00, 0x8b, 0x41, 0x14, 0x85, 0xc0, 0x57, 0x75, 0x06, 0x8d,
                                 0x81, 0xa8, 0x00, 0x00, 0x00, 0x8b, 0xc8, 0xe8, 0xd2, 0x50, 0xd3, 0xff, 0x8b, 0x38, 0x83, 0x7e, 0x60, 0xff};
const uint8_t kNow[4] = {0x8d, 0x41, 0x14, 0xc3};

struct LegacyWorld {
    LegacyMem m;
    uintptr_t base = 0x400000, delta = 0;
    uintptr_t core = 0x20000000, app = 0x21000000, record = 0x22000000, items = 0x22100000, editor = 0x23000000;
    uintptr_t ghosts[2] = {0x24000000, 0x25000000};
    ck::IdTable ids;
    void code(uintptr_t at, bool good) {
        delta = at - 0x400000;
        base = at;
        m.put(0x009e3140 + delta, kEswcTick, sizeof(kEswcTick));
        m.put(0x00718230 + delta, kNow, sizeof(kNow));
        if (!good) m.bytes[0x009e3140 + delta + 0x0b] = 0x18; // another core field
    }
    void build(int nGhosts) {
        code(0x400000, true);
        m.u32(0x00c961a8, static_cast<uint32_t>(core)); // the core global (as linked: no relocations in these exes)
        m.u32(core + 0x14, 0);                           // no Time block running
        setNow(5000);
        m.u32(app + 0x144, static_cast<uint32_t>(record));
        m.u32(app + 0x1d0, 0);
        m.cls[record] = "CConstructionReplayRecord";
        m.u32(record + 0x48, static_cast<uint32_t>(nGhosts));
        m.u32(record + 0x4c, static_cast<uint32_t>(items));
        for (int i = 0; i < nGhosts; i++) {
            const uintptr_t g = ghosts[i];
            m.u32(items + i * 4u, static_cast<uint32_t>(g));
            m.cls[g] = "CConstructionGhost";
            replaying(i, 0x009e3140 + delta);
            m.u32(g + 0x60, 2000);                  // the clock started at 2000: race time = now - 2000
            m.u32(g + 0x64, static_cast<uint32_t>(g + 0x800)); // ReplayMobil
            m.u32(g + 0xcc, 61410);                  // RaceTime
            // checkpoint times {count, items} of {time, score}, the finish last
            const uint32_t cps[] = {12670, 0, 21470, 0, 31850, 0, 50900, 0, 61410, 0};
            m.u32(g + 0x88, 5);
            m.u32(g + 0x8c, static_cast<uint32_t>(g + 0x900));
            m.put(g + 0x900, cps, sizeof(cps));
        }
        m.u32(record + 0x6c, nGhosts == 1 ? 61500 : 0); // EventsDuration: inputs only with one ghost
        // the input store behind it: {count, items, capacity, head}, the action names at +0x2c
        const uintptr_t store = record + 0x70, ev = 0x26000000;
        const uint32_t raw[][2] = {{116530, 4u << 24 | 1}, {106000, 3u << 24 | 1}, {105000, 2u << 24 | 1},
                                   {100010, 1u << 24 | 1}, {100000, 0u << 24 | 1}}; // newest first
        m.put(ev, raw, sizeof(raw));
        m.u32(store, 5);
        m.u32(store + 4, static_cast<uint32_t>(ev));
        m.u32(store + 8, 5);
        m.u32(store + 0xc, 0);
        const char* names[] = {"_FakeIsRaceRunning", "Accelerate", "SteerLeft", "Brake", "_FakeFinishLine"};
        const uintptr_t idItems = 0x26100000, table = 0x26200000, pool = 0x26300000, data = 0x26400000;
        uint32_t off = 0;
        for (uint32_t i = 0; i < 5; i++) {
            m.u32(idItems + i * 4, 0x40000000u | i);
            m.u32(data + i * 4, off);
            m.put(pool + off, names[i], strlen(names[i]) + 1);
            off += static_cast<uint32_t>(strlen(names[i])) + 1;
        }
        m.u32(store + 0x2c, 5);
        m.u32(store + 0x30, static_cast<uint32_t>(idItems));
        m.u32(0x00c9639c, static_cast<uint32_t>(table));
        m.u32(table + 4, static_cast<uint32_t>(pool));
        m.u32(table + 0x14, static_cast<uint32_t>(data));
        ids.global = 0x00c9639c;
        ids.stride = 12;
        ids.base = 0x14;
    }
    void setNow(int ms) { m.u32(core + 0xa8 + 0x14, static_cast<uint32_t>(ms)); }
    void replaying(int i, uintptr_t fn) {
        const uintptr_t g = ghosts[i], tick = g + 0x400;
        m.u32(g + 0x5c, fn ? static_cast<uint32_t>(tick) : 0);
        m.u32(tick + 0x1c, static_cast<uint32_t>(fn));
        m.u32(tick + 0x20, static_cast<uint32_t>(g));
    }
    ck::LegacyReplayLayout layout(uint32_t stamp = 0x5ce7272f) {
        std::string log;
        return ck::legacyReplayLayout(m, &eswcOffset, stamp, base, &log);
    }
};

std::string legacyCar(const ck::ReplayWatcher& w) {
    char out[96];
    snprintf(out, sizeof(out), "%s steer=%.2f gas=%.2f brake=%.2f", w.watching() ? "ok" : "none", w.car().steer, w.car().gas, w.car().brake);
    return out;
}

void testLegacyReplay() {
    printf("===== ESWC/Sunrise/Original: the replay clock and its ghost\n");
    {
        uint8_t b[0x24];
        memcpy(b, kEswcTick, sizeof(b));
        ck::LegacyReplayCode c;
        check(ck::parseLegacyReplayTick(b, kNow, &c) && c.core == 0x00c961a8 && c.timer == 0xa8 && c.start == 0x60,
              "ESWC's tick: core 00c961a8, timer +0xa8, start +0x60");
        check(ck::legacyReplayNowVa(b, 0x009e3140) == 0x00718230, "the call goes to ESWC's now (00718230)");
        const uint8_t sun[0x24] = {0x56, 0x8b, 0xf1, 0x8b, 0x0d, 0xf8, 0xb4, 0xb8, 0x00, 0x8b, 0x41, 0x14, 0x85, 0xc0, 0x57, 0x75, 0x06, 0x8d,
                                   0x81, 0xb0, 0x00, 0x00, 0x00, 0x8b, 0xc8, 0xe8, 0xa2, 0x0c, 0x09, 0x00, 0x8b, 0x38, 0x83, 0x7e, 0x60, 0xff};
        check(ck::parseLegacyReplayTick(sun, kNow, &c) && c.core == 0x00b8b4f8 && c.timer == 0xb0 &&
                  ck::legacyReplayNowVa(sun, 0x00521270) == 0x005b1f30,
              "Sunrise's tick: core 00b8b4f8, timer +0xb0, now 005b1f30");
        const uint8_t ret[4] = {0x8d, 0x41, 0x18, 0xc3};
        check(!ck::parseLegacyReplayTick(b, ret, &c), "a different now accessor: refused");
        b[0x0b] = 0x18;
        check(!ck::parseLegacyReplayTick(b, kNow, &c), "a different tick: refused");
        int t = 0;
        check(ck::legacyReplayTime(7000, 2000, &t) && t == 5000 && !ck::legacyReplayTime(7000, -1, &t), "time = now - start; start -1: not yet");
    }
    {
        LegacyWorld w;
        w.build(1);
        check(!w.layout(0x12345678).ok, "an exe I have not read: no replays");
        w.code(0x400000, false);
        check(!w.layout().ok, "tick code that differs: no replays");
    }
    {
        LegacyWorld w;
        w.build(1);
        const ck::LegacyReplayLayout L = w.layout();
        check(L.ok && L.core == 0x00c961a8 && L.timer == 0xa8 && L.replayTick == 0x009e3140, "ESWC: layout from the code and the members");
        ck::ReplayWatcher r(L);
        r.poll(w.m, w.ids, w.app);
        check(!r.playing() && r.stage() == ck::ReplayWatcher::Stage::Waiting && r.seenTime() == 3000, "first poll: ghost found, not shown until its time moves");
        w.setNow(5000 + 1000);
        r.poll(w.m, w.ids, w.app);
        check(r.playing() && r.timeMs() == 4000 && r.ghost() == w.ghosts[0], "time moved: plays at now - start (4.00 s)");
        check(legacyCar(r) == "ok steer=0.00 gas=1.00 brake=0.00", "its inputs at 4.00 s: gas: " + legacyCar(r));
        w.setNow(2000 + 5500);
        r.poll(w.m, w.ids, w.app);
        check(legacyCar(r) == "ok steer=-1.00 gas=1.00 brake=0.00", "at 5.50 s: left and gas: " + legacyCar(r));
        // a Time block of the MediaTracker runs: its own timer
        w.m.u32(w.core + 0x14, 0x20100000);
        w.m.u32(0x20100000 + 0x14, 2000 + 6500);
        r.poll(w.m, w.ids, w.app);
        check(r.timeMs() == 6500 && legacyCar(r) == "ok steer=-1.00 gas=1.00 brake=1.00", "a Time block's timer counts while it runs: " + legacyCar(r));
        w.m.u32(w.core + 0x14, 0);
        std::vector<int> cps;
        int rt = 0;
        check(r.ghostRun(w.m, &cps, &rt) && cps.size() == 5 && cps[0] == 12670 && cps.back() == 61410 && rt == 61410,
              "the ghost's checkpoint times (+0x88), finish = RaceTime");
        // my own race records into the app's replay: its ghost has the record tick, not the replay tick
        w.replaying(0, 0x009e30c0);
        w.setNow(9000);
        r.poll(w.m, w.ids, w.app);
        check(!r.playing() && r.stage() == ck::ReplayWatcher::Stage::NoGhost, "a ghost that records: no replay");
        // stopped (the ghost's stop clears +0x5c): no replay
        w.replaying(0, 0);
        r.poll(w.m, w.ids, w.app);
        check(!r.playing(), "a stopped ghost: no replay");
        // a ghost whose tick object belongs to another ghost
        w.replaying(0, 0x009e3140);
        w.m.u32(w.ghosts[0] + 0x400 + 0x20, 0x29000000);
        r.poll(w.m, w.ids, w.app);
        check(!r.playing(), "a tick object of another ghost: no replay");
        w.replaying(0, 0x009e3140);
        // standing still: shown a while, then no longer (a paused game, an ended replay the game did not stop)
        r.poll(w.m, w.ids, w.app);
        w.setNow(9100);
        r.poll(w.m, w.ids, w.app);
        check(r.playing(), "plays again once its time moves");
        for (int i = 0; i < ck::ReplayWatcher::kStillPolls + 1; i++) r.poll(w.m, w.ids, w.app);
        check(!r.playing(), "stood still for long: no longer shown");
        // not a replay record in the app
        w.m.cls[w.record] = "CConstructionChallenge";
        w.setNow(9200);
        r.poll(w.m, w.ids, w.app);
        check(!r.playing() && r.stage() == ck::ReplayWatcher::Stage::None, "the app's record is not a CConstructionReplayRecord: nothing");
    }
    {
        // two ghosts: the replay editor's followed one; no inputs (the game keeps none with more than one ghost)
        LegacyWorld w;
        w.build(2);
        w.m.u32(w.ghosts[1] + 0x60, 1000);
        w.m.u32(w.app + 0x1d0, static_cast<uint32_t>(w.editor));
        w.m.cls[w.editor] = "CConstructionEditorReplay";
        w.m.u32(w.editor + 0x13c, 1);
        ck::ReplayWatcher r(w.layout());
        r.poll(w.m, w.ids, w.app);
        check(r.playing() && r.editor() && r.ghost() == w.ghosts[1] && r.timeMs() == 4000 && !r.watching(),
              "replay editor: its GhostRefIndex ghost at once, no inputs with two ghosts");
        check(r.noInputs() == ck::ReplayWatcher::NoInputs::ManyGhosts && r.source().ghosts == 2 && r.source().duration == 0,
              "two ghosts: said so (2 ghosts, EventsDuration 0)");
        w.m.u32(w.editor + 0x13c, 0xffffffffu);
        r.poll(w.m, w.ids, w.app);
        check(r.playing() && r.ghost() == w.ghosts[0], "no followed ghost: the first that replays");
        // rebased exe (TMLoader): the tick at its address in memory
        LegacyWorld z;
        z.build(1);
        z.code(0x10400000, true);
        z.replaying(0, 0x009e3140 + z.delta);
        const ck::LegacyReplayLayout L = z.layout();
        ck::ReplayWatcher q(L);
        q.poll(z.m, z.ids, z.app);
        z.setNow(7000);
        q.poll(z.m, z.ids, z.app);
        check(L.ok && L.replayTick == 0x109e3140 && q.playing() && q.timeMs() == 5000, "an exe at another base: the tick moved with it");
    }
    {
        // a replay file without inputs: the games' own Autosaves (Replays\Autosaves\<login>_<map>.Replay.Gbx) are written
        // with EventsDuration 0 and no events (all of mine in ESWC, Sunrise and Original); the loader then reads no store
        using Why = ck::ReplayWatcher::NoInputs;
        LegacyWorld w;
        w.build(1);
        w.m.u32(w.record + 0x6c, 0);
        w.m.u32(w.record + 0x70, 0);
        ck::ReplayWatcher r(w.layout());
        r.poll(w.m, w.ids, w.app);
        w.setNow(6000);
        r.poll(w.m, w.ids, w.app);
        check(r.playing() && r.timeMs() == 4000 && !r.watching() && r.noInputs() == Why::NoEvents && r.source().duration == 0 &&
                  r.source().ghosts == 1 && r.source().owner == w.record && r.source().offset == 0x70,
              "an autosave (EventsDuration 0, one ghost): plays, no inputs, said why");
        // the same replay saved with "Save replay" (My Replays): its inputs, from the record's store at +0x70
        w.m.u32(w.record + 0x6c, 61500);
        w.m.u32(w.record + 0x70, 5);
        w.setNow(7000);
        r.poll(w.m, w.ids, w.app);
        check(r.watching() && r.noInputs() == Why::Shown && r.source().owner == w.record && r.source().offset == 0x70 && r.source().count == 5 &&
                  r.source().duration == 61500 && legacyCar(r) == "ok steer=-1.00 gas=1.00 brake=0.00",
              "a saved replay with inputs: shown at 5.00 s (left and gas), from the record's store (+0x70): " + legacyCar(r));
        // a store whose header does not fit (capacity below count): not read, its header kept for the log
        LegacyWorld z;
        z.build(1);
        z.m.u32(z.record + 0x70 + 8, 3);
        ck::ReplayWatcher q(z.layout());
        q.poll(z.m, z.ids, z.app);
        z.setNow(6000);
        q.poll(z.m, z.ids, z.app);
        check(q.playing() && !q.watching() && q.noInputs() == Why::Unreadable && q.source().count == 5 && q.source().capacity == 3 &&
                  q.source().actions == 5 && q.source().known == 5,
              "a store that does not read: no inputs, its header for the log (count 5, capacity 3, 5 known names)");
        // without the id table: not yet
        LegacyWorld y;
        y.build(1);
        ck::ReplayWatcher u(y.layout());
        const ck::IdTable none;
        u.poll(y.m, none, y.app);
        y.setNow(6000);
        u.poll(y.m, none, y.app);
        check(u.playing() && !u.watching() && u.noInputs() == Why::NoNames, "no id table yet: no inputs, the names not known");
    }
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1600, 900);
    io.IniFilename = nullptr;
    unsigned char* px = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);
    HMODULE mod = LoadLibraryA(argv[1]);
    if (!mod) return 3;
    g_init = reinterpret_cast<HorizonPlugin_InitFn>(GetProcAddress(mod, HORIZON_EXPORT_INIT));
    g_shutdown = reinterpret_cast<HorizonPlugin_ShutdownFn>(GetProcAddress(mod, HORIZON_EXPORT_SHUTDOWN));
    g_overlay = reinterpret_cast<HorizonPlugin_DrawOverlayFn>(GetProcAddress(mod, HORIZON_EXPORT_DRAW_OVERLAY));
    g_menu = reinterpret_cast<HorizonPlugin_DrawMenuFn>(GetProcAddress(mod, HORIZON_EXPORT_DRAW_MENU));
    g_hook = reinterpret_cast<HookFn>(GetProcAddress(mod, "HorizonClient_TestHook"));
    if (!g_init || !g_shutdown || !g_overlay || !g_menu || !g_hook) return 4;
    // settings from 0.1 (Size changed, Style and Graph never touched): the old look stays
    {
        char exe[MAX_PATH];
        GetModuleFileNameA(nullptr, exe, MAX_PATH);
        std::string root = exe;
        root.resize(root.find_last_of('\\') + 1);
        chost::setup(HORIZON_GAME_ESWC, root + "inp-migrate\\", "input-display");
        chost::settings["Size"] = "1.300000";
        const HorizonHostApi api = chost::api();
        check(g_init(&api) == 0, "Init with 0.1 settings");
        char v[256] = {};
        g_hook("view", v, sizeof(v));
        check(strstr(v, "style=0 graph=1") != nullptr, std::string("0.1 settings keep Bars and the graph: ") + v);
        g_shutdown();
    }
    std::vector<std::string> games;
    for (int i = 2; i < argc; i++) games.push_back(argv[i]);
    if (games.empty()) games = {"eswc", "sunrise", "original", "tmnf", "tmuf"};
    for (const std::string& g : games) {
        const uint32_t game = g == "eswc" ? HORIZON_GAME_ESWC : g == "sunrise" ? HORIZON_GAME_SUNRISE : g == "original" ? HORIZON_GAME_ORIGINAL
                              : g == "tmuf" ? HORIZON_GAME_TMUF : HORIZON_GAME_TMNF;
        runGame(game, g.c_str());
        if (game & HORIZON_GAME_FOREVER) {
            runForeverReflection(game, g.c_str());
            runReplay(game, g.c_str());
        }
    }
    testTimeline();
    testLegacyReplay();
    printf("input_display_fakehost: %s (%d failed)\n", g_fail ? "FAILED" : "all passed", g_fail);
    ImGui::DestroyContext();
    return g_fail;
}

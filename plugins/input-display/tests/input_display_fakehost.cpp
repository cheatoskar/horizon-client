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
#include <string>
#include <vector>

#include "client_host.h"
#include "imgui.h"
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

std::vector<ck::RawInput> raw(const std::vector<FakeInput>& in) {
    std::vector<ck::RawInput> r;
    for (const FakeInput& e : in) r.push_back({e.time, static_cast<uint32_t>(e.value) & 0xffffffu, e.name});
    return r;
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
    const ck::InputTimeline t = ck::makeTimeline(raw(kTas));
    check(t.events.size() == kTas.size() && t.events[1].timeMs == 10 && t.finishMs == 16530 && t.analogSteer && !t.invertAxis,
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
    // TMInterface's scripted runs: the clock 0xffff later, the marker on a x5 ms
    const ck::InputTimeline s = ck::makeTimeline(raw({{165535, "_FakeIsRaceRunning", 1}, {165545, "Accelerate", 1}, {166545, "SteerLeft", 1}}));
    check(at(s, 1100) == "ok steer=-1.00 gas=1.00 brake=0.00", "TMInterface clock offset taken from the start marker: " + at(s, 1100));
    // the newer of keys and axis wins
    const ck::InputTimeline m = ck::makeTimeline(raw({{100000, "_FakeIsRaceRunning", 1},
                                                      {100100, "SteerLeft", 1},
                                                      {100200, "Steer", -32768},
                                                      {100300, "SteerLeft", 0},
                                                      {100400, "Gas", 32768},
                                                      {100500, "Gas", -32768},
                                                      {100600, "Gas", 13107},
                                                      {100700, "Brake", 1}}));
    check(at(m, 150) == "ok steer=-1.00 gas=0.00 brake=0.00", "steer key: " + at(m, 150));
    check(at(m, 250) == "ok steer=0.50 gas=0.00 brake=0.00", "the newer analog steer wins over the held key: " + at(m, 250));
    check(at(m, 350) == "ok steer=0.00 gas=0.00 brake=0.00", "key released after it: the key's state (off) wins: " + at(m, 350));
    check(at(m, 450) == "ok steer=0.00 gas=1.00 brake=0.00", "analog gas 0.5 is full gas (game: from 0.3): " + at(m, 450));
    check(at(m, 550) == "ok steer=0.00 gas=0.00 brake=1.00", "analog gas -0.5 is full brake: " + at(m, 550));
    check(at(m, 650) == "ok steer=0.00 gas=0.00 brake=0.00", "analog gas 0.2 is nothing: " + at(m, 650));
    check(at(m, 750) == "ok steer=0.00 gas=0.00 brake=1.00", "brake key after the axis: " + at(m, 750));
    const ck::InputTimeline inv =
        ck::makeTimeline(raw({{100000, "_FakeDontInverseAxis", 1}, {100000, "_FakeIsRaceRunning", 1}, {100100, "Steer", 65536}}));
    check(inv.invertAxis && at(inv, 200) == "ok steer=1.00 gas=0.00 brake=0.00", "_FakeDontInverseAxis turns the steering: " + at(inv, 200));
    const ck::InputTimeline real =
        ck::makeTimeline(raw({{100000, "_FakeIsRaceRunning", 1}, {100100, "AccelerateReal", 0x10000}, {100200, "AccelerateReal", 0}}));
    check(at(real, 150) == "ok steer=0.00 gas=1.00 brake=0.00" && at(real, 250) == "ok steer=0.00 gas=0.00 brake=0.00", "AccelerateReal pedal");
}

std::string stateAfter(int ms) {
    chost::setReplayTime(ms);
    frame();
    return state();
}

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
    const HorizonHostApi api = chost::api();
    check(g_init(&api) == 0, "Init returns 0");
    chost::clearRace(); // Replays > View: no race
    frame();
    check(state().find("car=0 race=0") == 0 && state().find("replay=0") != std::string::npos, "menu, no replay: nothing");
    chost::setReplay({kTas}, false, 0);
    std::string s = stateAfter(1300);
    check(s.find("car=1") == 0 && s.find("replay=1 rt=1300 editor=0") != std::string::npos && s.find("steer=-1.00 gas=1.00") != std::string::npos,
          "watched replay: the ghost's inputs at its time: " + s);
    check(chost::logs.find("replay inputs: id table found") != std::string::npos, "the id table is found for the action names");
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
    chost::setReplay({kTas, right}, false, 1);
    s = stateAfter(1300);
    check(s.find("steer=1.00 gas=0.00") != std::string::npos, "the followed ghost (2nd of 2): " + s);
    chost::setReplay({kTas, right}, false, 0);
    s = stateAfter(1300);
    check(s.find("steer=-1.00 gas=1.00") != std::string::npos, "the followed ghost (1st of 2): " + s);
    chost::setReplay({{}, right}, false, -1);
    s = stateAfter(1300);
    check(s.find("steer=1.00") != std::string::npos, "no followed car: the first ghost with inputs: " + s);
    // a ghost without inputs (older replays): said so
    chost::setReplay({{}}, false, 0);
    s = stateAfter(1300);
    check(s.find("car=0") == 0 && s.find("replay=1") != std::string::npos, "a replay without inputs shows nothing: " + s);
    // the replay editor
    chost::setReplay({kTas}, true, 0);
    s = stateAfter(2000);
    check(s.find("car=1") == 0 && s.find("editor=1") != std::string::npos && s.find("steer=1.00 gas=1.00") != std::string::npos,
          "replay editor: " + s);
    // my own run goes first; the end-of-race replay plays over a finished race
    chost::setReplay({kTas}, false, 0);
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
    g_shutdown();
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
    printf("input_display_fakehost: %s (%d failed)\n", g_fail ? "FAILED" : "all passed", g_fail);
    ImGui::DestroyContext();
    return g_fail;
}

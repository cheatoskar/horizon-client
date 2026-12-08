// The replay clock of the 2006 engine (TM Nations ESWC, TM Sunrise, TM Original): what a replay shows now.
//
// Static RE of the three exes (2026-12-08, Python/capstone over copies of the exes I play, no game run). A replay
// plays its ghosts (CConstructionGhost, a CGameGhost) from their samples; the race time a ghost shows is not
// written anywhere, the ghost computes it each tick:
//
// - CGameGhost's replay start (ESWC 0x009e3590; it stores the callback at Sunrise 0x00521799, Original 0x00521239) keeps its ReplayMobil at
//   +0x64, the start of its clock at +0x60 (the media track starts it with 0; -1: taken at its first tick) and a
//   core callback at +0x5c: an object whose +0x1c is the function and +0x20 the ghost (ESWC 0x004915b0). Replaying
//   it is the replay tick below; recording (a race of my own) another function. So a ghost replays exactly when
//   its +0x5c object holds the replay tick and itself.
// - The replay tick (ESWC 0x009e3140, Sunrise 0x00521270, Original 0x00520d10):
//       push esi; mov esi, ecx; mov ecx, [core]; mov eax, [ecx+14h]; test eax, eax; push edi; jne +6;
//       lea eax, [ecx+timer]; mov ecx, eax; call now; mov edi, [eax]; cmp dword ptr [esi+60h], -1 ...
//   now: the core's active timer (+0x14: a MediaTracker Time block's own timer while one runs, else the game
//   timer at +0xa8 ESWC / +0xb0 Sunrise, Original), its time at +0x14 (now = lea eax, [ecx+14h]; ret). The tick
//   then shows the sample at (now - ghost+0x60) / SavedPeriod: that difference is the race time shown, in ms.
//   The core global and the timer offset are taken from these code bytes, and nothing is read when they differ.
// - The ghost's stop (ESWC 0x009e36e0) releases the callback and the mobil: +0x5c = 0, +0x60 = -1, +0x64 = 0.
// - CConstructionGhost's checkpoint times: chunk 0x2401B00B (ESWC 0x006b97d6, Sunrise 0x007d3b10, Original
//   0x007d2590) reads {count, {time, score}*} into +0x84: count at +0x88, items at +0x8c, 8 bytes each (the finish
//   last; my ESWC replay "Track 09": 12670, 21470, 31850, 50900, 61410 = its RaceTime).
// - The replay that is open: CConstructionGame.ReplayRecord (CConstructionReplayRecord), its Ghosts; its inputs
//   (only with one ghost) behind EventsDuration, times race time + 100000 (docs/plugins/input-display.md).
// - Playback never reads the inputs: the tick's body (ESWC 0x009e3190, Sunrise 0x005212c0, Original 0x00520d60) hands
//   two samples from ghost +0x44 to the ReplayMobil's vtable +0x124 (ESWC CSceneToyVehicle 0x00615470), which sets the
//   car's look, not InputSteer/Gas/Brake. The games' own Autosaves are saved with EventsDuration 0 and no events (all of
//   mine, 2026-12-08): such a replay has no inputs to show.
#pragma once

#include <cstdint>
#include <cstring>

namespace ck {

struct LegacyReplayExe {
    uint32_t timestamp;  // the exe's PE timestamp (as reflect.cpp keys it)
    uint32_t replayTick; // link address of CGameGhost's replay tick
    const char* name;
};

constexpr LegacyReplayExe kLegacyReplayExes[] = {
    {0x5ce7272f, 0x009e3140, "ESWC"},     // TMN ESWC unofficial 1.80
    {0x5cc8f0cf, 0x00521270, "Sunrise"},  // TM Sunrise Win10 repack
    {0x5d337477, 0x00520d10, "Original"}, // TM Original (Online Patch v2 community exe)
};

inline const LegacyReplayExe* legacyReplayExe(uint32_t timestamp) {
    for (const LegacyReplayExe& e : kLegacyReplayExes)
        if (e.timestamp == timestamp) return &e;
    return nullptr;
}

constexpr int kLegacyGhostTick = 0x5c;  // CGameGhost: the core callback (its +0x1c function, +0x20 the ghost)
constexpr int kLegacyTickFn = 0x1c, kLegacyTickObj = 0x20;
constexpr int kLegacyCoreActiveTimer = 0x14; // core: a Time block's timer while one runs (else 0)
constexpr int kLegacyTimerNow = 0x14;   // timer: its time (ms)
constexpr int kLegacyGhostCps = 0x88;   // CConstructionGhost: {count, items} of {time, score}

// What the tick's code says (see above).
struct LegacyReplayCode {
    uint32_t core = 0;  // address of the core global (as linked: add the image's delta)
    int timer = 0;      // the core's game timer
    int start = 0;      // CGameGhost: the start of its clock (0x60)
};

// b: the tick's first 0x24 bytes; tickVa: where they are; nowBytes: the 4 bytes at the call's target (read by the
// caller from nowVa, see legacyReplayNowVa). False when the code is not the one described above.
inline uint32_t legacyReplayNowVa(const uint8_t* b, uint32_t tickVa) {
    int32_t rel = 0;
    memcpy(&rel, b + 0x1a, 4);
    return tickVa + 0x1e + static_cast<uint32_t>(rel);
}

inline bool parseLegacyReplayTick(const uint8_t* b, const uint8_t* nowBytes, LegacyReplayCode* out) {
    static const uint8_t head[] = {0x56, 0x8b, 0xf1, 0x8b, 0x0d};
    static const uint8_t mid[] = {0x8b, 0x41, 0x14, 0x85, 0xc0, 0x57, 0x75, 0x06, 0x8d, 0x81};
    static const uint8_t now[] = {0x8d, 0x41, 0x14, 0xc3};
    if (memcmp(b, head, sizeof(head)) != 0 || memcmp(b + 9, mid, sizeof(mid)) != 0) return false;
    if (b[0x17] != 0x8b || b[0x18] != 0xc8 || b[0x19] != 0xe8 || b[0x1e] != 0x8b || b[0x1f] != 0x38) return false;
    if (b[0x20] != 0x83 || b[0x21] != 0x7e || b[0x23] != 0xff) return false;
    if (!nowBytes || memcmp(nowBytes, now, sizeof(now)) != 0) return false;
    LegacyReplayCode c;
    memcpy(&c.core, b + 5, 4);
    uint32_t timer = 0;
    memcpy(&timer, b + 0x13, 4);
    c.timer = static_cast<int>(timer);
    c.start = b[0x22];
    if (c.core < 0x400000u || timer == 0 || timer > 0x400u || c.start == 0) return false;
    *out = c;
    return true;
}

// The race time a replaying ghost shows: now (the active timer's time) minus the ghost's start. False: not known yet
// (start -1: the tick takes it at its first run) or not plausible.
inline bool legacyReplayTime(int32_t now, int32_t start, int* out) {
    if (start == -1) return false;
    const int64_t t = static_cast<int64_t>(now) - static_cast<int64_t>(start);
    if (t < -600000 || t > 86400000) return false;
    *out = static_cast<int>(t);
    return true;
}

// Does ghost g replay now: its callback object holds the replay tick and g itself, and it has its ReplayMobil (a stopped
// ghost has neither; a ghost that records, my own run, holds another function)? M: a ck::Mem (get<T>, ptr).
template <typename M> bool legacyGhostReplays(M& m, uintptr_t g, uintptr_t replayTick, int mobilOff) {
    uintptr_t tick = 0, mobil = 0;
    uint32_t fn = 0, obj = 0;
    return m.ptr(g, kLegacyGhostTick, &tick) && m.get(tick + kLegacyTickFn, &fn) && m.get(tick + kLegacyTickObj, &obj) &&
           fn == replayTick && obj == g && m.ptr(g, mobilOff, &mobil);
}

} // namespace ck

// A ghost from a .Replay.Gbx added to the running solo race (TMNF/TMUF): the addresses, the code checks and the pure
// decisions, so they can be unit tested without a game. gamectl.cpp addRaceGhost() does the calls.
//
// How the game keeps ghosts in a solo race (static, TMNF with map symbols, my RE notes,
// play-against.md section 6): CTrackManiaRace+0x520 is a CFastBuffer<CMwNodRef<CGameCtnGhost>> {count, items,
// capacity} of opponent ghosts (+0x538 is the one reference ghost of the medal mode). Every restart of the run
// (CTrackManiaRace::ResetPlayer for the local player) calls Ghosts_Restart(startTime), which calls
// Ghosts_ResetGhost(ghost, startTime, 0, i) for each entry: a ghost that has no car yet (ghost+0x90 == 0) gets one
// (StartReplay_Prepare: the game's player mobil, added to the scene) and starts driving at startTime. The list is only
// rebuilt when the player picks opponents (AddSelectedGhosts), a new race starts (Init / Ghosts_SetFromSelection) or the
// race ends (Ghosts_Clear releases every entry). The game fills it from a replay file in
// CTrackManiaRace1P::LoadGhostFromIndex: s_CryptedCheckMedalTimes = 0; LoadFromFid(&rec, fid, 7);
// s_CryptedCheckMedalTimes = 1; AddRef(rec); rec is a CGameCtnReplayRecord (0x3093000); ghost = rec+0x18 items[i];
// Duplicate(&ghost, 0) (a copy of its own); Release(rec). addRaceGhost does exactly that and appends the copy with the
// buffer's own Add (which takes the reference), then, if the run is going, Ghosts_ResetGhost for it with the run's
// start time (CTrackManiaPlayerInfo+0x2ac, written from the same argument by ResetStateValues).
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "gamectl/gamectl.h"

namespace gamectl {

enum GhostFn : int {
    kFindFid = 0,        // CSystemEngine::FindFid(CSystemFids* = 0, const CFastStringInt& path, int create) thiscall
    kLoadFromFid,        // CSystemArchiveNod::LoadFromFid(CMwNod*&, CSystemFid*, EArchive) cdecl
    kDuplicate,          // CSystemArchiveNod::Duplicate(CMwNod*&, int) cdecl
    kAddRef,             // CMwNod::MwAddRef thiscall
    kRelease,            // CMwNod::MwRelease thiscall
    kBufAdd,             // CFastBuffer<CMwNodRef<CGameCtnGhost>>::Add(const CMwNodRef&) thiscall
    kResetGhost,         // CTrackManiaRace::Ghosts_ResetGhost(CGameCtnGhost*, ulong startTime, int isMain, ulong index) thiscall
    kLocalInfo,          // CGameRace::GetLocalPlayerInfo() thiscall
    // checked, never called
    kLoadGhostFromIndex, // CTrackManiaRace1P::LoadGhostFromIndex: the recipe, its call targets and the global
    kGhostsRestart,      // CTrackManiaRace::Ghosts_Restart: race+0x538, race+0x520, calls ResetGhost
    kFillPrevious,       // CTrackManiaRace::Ghosts_FillPreviousRaceGhosts: race+0x520, calls Add
    kResetPlayer,        // CTrackManiaRace::ResetPlayer: GetLocalPlayerInfo, Ghosts_Restart
    kResetState,         // CTrackManiaPlayerInfo::ResetStateValues: start time -> info+0x2ac
    kManiaCode,          // CTrackManiaMenus::LaunchManiaCodeAction: TheMainEngine, FindFid
    kDirectOpp,          // CTrackManiaRace1P::SetDirectOpponentGhosts: the game's own map check
    kGhostFnCount
};
enum GhostGlobal : int { kMainEngine = 0, kCrypted, kGhostGlobalCount };

struct GhostSpec {
    Game game;
    uintptr_t fn[kGhostFnCount];
    uintptr_t global[kGhostGlobalCount]; // CMwEngineMain::TheMainEngine, CGameCtnChallenge::s_CryptedCheckMedalTimes
};

// Link addresses (image base 0x400000). TMNF from the map symbols [D], TMUF by masked byte compare (port.py) and every
// wiring entry below checked in both exes (tm-re\scripts\ghostsig.py, "ALL OK" 2026-11-24).
inline const GhostSpec* findGhostSpec(Game g) {
    static const GhostSpec kSpecs[] = {
        {Game::Tmnf,
         {0x0041d5b0, 0x0041ac00, 0x0041b830, 0x00923e60, 0x00924910, 0x004fcc10, 0x004fc4e0, 0x005ddb50, 0x00472a20,
          0x004fc900, 0x004fcc60, 0x004831f0, 0x004af2d0, 0x004fb950, 0x00473be0},
         {0x00d73300, 0x00ce8e98}},
        {Game::Tmuf,
         {0x0041d5d0, 0x0041ac10, 0x0041b840, 0x00923e70, 0x00924920, 0x004fc890, 0x004fc160, 0x005ddc20, 0x004727b0,
          0x004fc580, 0x004fc8e0, 0x00482fe0, 0x004af060, 0x004fb5d0, 0x00473970},
         {0x00d74960, 0x00ceae98}},
    };
    for (const GhostSpec& s : kSpecs)
        if (s.game == g) return &s;
    return nullptr;
}

// Signatures: "??" = not compared (relocated dwords and call offsets). The same strings match both exes.
struct GhostSig {
    GhostFn fn;
    size_t offset; // from the function start
    const char* hex;
    // Functions addRaceGhost calls: length of the whole first instructions (>= 5 bytes) that another mod's hook may have
    // replaced with "e9 rel32" plus filler. My test 2026-11-25: CoreMod 1.0.12 hooks Duplicate ("e9 .. .. .. .. cc cc"),
    // so the strict compare refused every TMUF with CoreMod. A hooked start is accepted and the rest compared; the
    // wiring below still proves it is the game's function. 0 = must match from the first byte.
    size_t hookable = 0;
};
inline const GhostSig* ghostSigs(size_t* count) {
    static const GhostSig kSigs[] = {
        {kFindFid, 0, "6a ff 68 ?? ?? ?? ?? 64 a1 00 00 00 00 50 83 ec 08 56 a1 ?? ?? ?? ?? 33", 7},
        {kLoadFromFid, 0, "6a ff 68 ?? ?? ?? ?? 64 a1 00 00 00 00 50 81 ec f0 00 00 00 56 a1 ?? ??", 7},
        {kDuplicate, 0, "51 56 e8 ?? ?? ?? ?? 8b 0d ?? ?? ?? ?? 6a 01 89 44 24 08 e8 ?? ?? ?? ??", 7},
        {kAddRef, 0, "83 41 04 01 8b 41 04 c3", 7},
        {kRelease, 0, "51 53 8b d9 57 8b 7b 04 83 ef 01 89 7c 24 08 89", 5},
        {kBufAdd, 0, "53 55 56 57 8b f1 8b 3e 83 c7 01 57 e8 ?? ?? ?? ?? 8b 06 8b 4e 04 8b 54", 6},
        // ghost+0x90 (its car) decides between a full start and a restart
        {kResetGhost, 0, "83 ec 14 53 56 8b 74 24 20 33 db 3b f3 57 8b f9 0f 84 87 00 00 00 39 9e 90 00 00 00 74 17 8b ce", 5},
        {kLocalInfo, 0, "56 8b f1 8b 4e 18 85 c9 74 2c 8b 01 8b 90 18 01 00 00 ff d2 85 c0 74 1e 8b 4e 18 8b 01 8b 90 18", 6},
        // lea esi,[ecx+0x560] ... mov [s_Crypted],ebx ... push 7 ... call LoadFromFid ... push 0x3093000 (replay record)
        {kLoadGhostFromIndex, 0,
         "51 57 8b 7c 24 0c 83 ff ff 75 07 33 c0 5f 59 c2 04 00 53 56 8d b1 60 05 00 00 33 db 57 8b ce 89 5c 24 10 e8 ?? ?? ?? ?? "
         "8b 00 8b 40 38 89 5c 24 14 89 1d ?? ?? ?? ?? 8b 48 14 6a 07 51 8d 54 24 1c 52 e8 ?? ?? ?? ?? 8b 4c 24 20 83 c4 0c 3b cb "
         "c7 05 ?? ?? ?? ?? 01 00 00 00 74 44 e8 ?? ?? ?? ?? 8b 4c 24 14 8b 01 8b 50 10 68 00 30 09 03 ff d2 85 c0 74 5e"},
        // mov eax,[edi+0x538] ... lea ebx,[edi+0x520]
        {kGhostsRestart, 0, "53 55 56 57 8b f9 8b 87 38 05 00 00 85 c0 74 11 8b 4c 24 14 6a 00 6a 01 51 50 8b cf e8 ?? ?? ?? ?? 8d 9f 20 05 00 00"},
        {kFillPrevious, 0, "53 55 56 8b f1 57 8d be 2c 05 00 00 8b cf e8 ?? ?? ?? ?? 8d 9e 20 05 00 00"},
        // mov [esi+0x2ac],edi (start time)
        {kResetState, 0, "8b 44 24 08 53 55 56 57 8b 7c 24 14 33 ed 8b f1 55 55 89 be ac 02 00 00 89 be b8 02 00 00"},
        // replay+0x24 challenge, race+0xc4 challenge, ident at +0xdc / +0xe0
        {kDirectOpp, 0x45,
         "8b 50 24 8b 85 c4 00 00 00 8b b0 dc 00 00 00 05 dc 00 00 00 3b b2 dc 00 00 00 0f 85 ?? ?? ?? ?? 8b 40 04 3b 82 e0 00 00 00"},
    };
    *count = sizeof(kSigs) / sizeof(kSigs[0]);
    return kSigs;
}

// Wiring: the call at fn+offset (E8 opcode) goes to `target` (a GhostFn), or the dword at fn+offset is a global.
struct GhostWire {
    GhostFn fn;
    size_t offset;
    bool isCall;
    int target; // GhostFn for calls, GhostGlobal for absolute operands
};
inline const GhostWire* ghostWiring(size_t* count) {
    static const GhostWire kWires[] = {
        {kLoadGhostFromIndex, 0x33, false, kCrypted},     {kLoadGhostFromIndex, 0x42, true, kLoadFromFid},
        {kLoadGhostFromIndex, 0x52, false, kCrypted},     {kLoadGhostFromIndex, 0x5c, true, kAddRef},
        {kLoadGhostFromIndex, 0xcb, true, kDuplicate},    {kLoadGhostFromIndex, 0xd7, true, kRelease},
        {kGhostsRestart, 0x1c, true, kResetGhost},        {kGhostsRestart, 0x4b, true, kResetGhost},
        {kFillPrevious, 0x33, true, kBufAdd},             {kResetPlayer, 0x219, true, kLocalInfo},
        {kResetPlayer, 0x236, true, kGhostsRestart},      {kManiaCode, 0x17d, false, kMainEngine},
        {kManiaCode, 0x195, true, kFindFid},
    };
    *count = sizeof(kWires) / sizeof(kWires[0]);
    return kWires;
}

// Fields (TMNF = TMUF, all inside the signatures above).
constexpr size_t kRaceGhosts = 0x520;      // CTrackManiaRace: opponent ghosts {count, items, capacity}
constexpr size_t kRaceChallenge = 0xc4;    // CTrackManiaRace: the race's challenge
constexpr size_t kChallengeIdent = 0xdc;   // CGameCtnChallenge: SGameCtnIdentifier {uid id, collection id, author id}
constexpr size_t kRecordGhosts = 0x18;     // CGameCtnReplayRecord: ghosts {count, items, capacity}
constexpr size_t kRecordChallenge = 0x24;  // CGameCtnReplayRecord: the embedded challenge (BuildMergedReplay needs it)
constexpr size_t kGhostRaceTime = 0xe8;    // CGameCtnGhost: race time, -1 = no finish (GetBestCurrentOpponent)
constexpr size_t kGhostCar = 0x90;         // CGameCtnGhost: its CGameMobil once it drove
constexpr size_t kInfoStartTime = 0x2ac;   // CTrackManiaPlayerInfo: start time of the run (ResetStateValues)
constexpr size_t kInfoRaceState = 0x314;   // CTrackManiaPlayerInfo.RaceState: 0 before the start, 1 running, 2 finished
constexpr uint32_t kReplayRecordClass = 0x03093000;
constexpr uint32_t kArchiveReplay = 7;     // the EArchive LoadGhostFromIndex and BuildMergedReplay use
constexpr int kMaxAddedGhosts = 8;         // per race: more is refused (WrongState)

// ---- signature matching (pure)
inline int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
// Length in bytes of a "xx ?? xx" string (0 if malformed).
inline size_t hexSigLen(const char* hex) {
    size_t n = 0;
    for (const char* p = hex; *p;) {
        if (*p == ' ') {
            p++;
            continue;
        }
        if (!p[1]) return 0;
        const bool wild = p[0] == '?' && p[1] == '?';
        if (!wild && (hexNibble(p[0]) < 0 || hexNibble(p[1]) < 0)) return 0;
        n++;
        p += 2;
    }
    return n;
}
inline bool hexSigMatches(const char* hex, const uint8_t* got, size_t n) {
    size_t i = 0;
    for (const char* p = hex; *p;) {
        if (*p == ' ') {
            p++;
            continue;
        }
        if (!p[1] || i >= n) return false;
        if (!(p[0] == '?' && p[1] == '?')) {
            const int hi = hexNibble(p[0]), lo = hexNibble(p[1]);
            if (hi < 0 || lo < 0 || got[i] != static_cast<uint8_t>(hi * 16 + lo)) return false;
        }
        i++;
        p += 2;
    }
    return i > 0;
}

// Reads n bytes at a runtime address (SEH-guarded in the game, a fake in the tests).
using ByteReader = bool (*)(uintptr_t addr, uint8_t* out, size_t n, void* ctx);

// Every signature and wiring entry against the code at runtime (delta = image base - 0x400000). why: what failed.
// hexSigMatches from byte `from` on (the bytes before it are not compared).
inline bool ghostSigMatchesFrom(const char* hex, const uint8_t* got, size_t n, size_t from) {
    size_t i = 0;
    for (const char* p = hex; *p;) {
        if (*p == ' ') {
            p++;
            continue;
        }
        if (!p[1] || i >= n) return false;
        if (i >= from && !(p[0] == '?' && p[1] == '?')) {
            const int hi = hexNibble(p[0]), lo = hexNibble(p[1]);
            if (hi < 0 || lo < 0 || got[i] != static_cast<uint8_t>(hi * 16 + lo)) return false;
        }
        i++;
        p += 2;
    }
    return i > from;
}

// hooked (optional): bit per GhostFn whose start another mod hooked (accepted, logged).
inline bool ghostCodeOk(const GhostSpec& s, uintptr_t delta, ByteReader rd, void* ctx, char* why, size_t whyCap,
                        uint32_t* hooked = nullptr) {
    static const char* const kNames[kGhostFnCount] = {"FindFid", "LoadFromFid", "Duplicate", "MwAddRef", "MwRelease",
                                                      "CFastBuffer::Add", "Ghosts_ResetGhost", "GetLocalPlayerInfo",
                                                      "LoadGhostFromIndex", "Ghosts_Restart", "Ghosts_FillPreviousRaceGhosts",
                                                      "ResetPlayer", "ResetStateValues", "LaunchManiaCodeAction",
                                                      "SetDirectOpponentGhosts"};
    auto fail = [&](const char* what, GhostFn fn, size_t off) {
        if (why && whyCap) {
            size_t i = 0;
            for (const char* p = what; *p && i + 1 < whyCap; p++) why[i++] = *p;
            for (const char* p = " "; *p && i + 1 < whyCap; p++) why[i++] = *p;
            for (const char* p = kNames[fn]; *p && i + 1 < whyCap; p++) why[i++] = *p;
            static const char kHex[] = "0123456789abcdef";
            if (i + 7 < whyCap) {
                why[i++] = '+';
                why[i++] = '0';
                why[i++] = 'x';
                for (int sh = 8; sh >= 0; sh -= 4)
                    if (sh <= 4 || (off >> sh)) why[i++] = kHex[(off >> sh) & 0xf];
            }
            why[i] = 0;
        }
        return false;
    };
    size_t n = 0;
    const GhostSig* sigs = ghostSigs(&n);
    for (size_t k = 0; k < n; k++) {
        uint8_t b[256] = {};
        const size_t len = hexSigLen(sigs[k].hex);
        if (!len || len > sizeof(b)) return fail("bad signature of", sigs[k].fn, sigs[k].offset);
        if (!rd(s.fn[sigs[k].fn] + delta + sigs[k].offset, b, len, ctx))
            return fail("unreadable", sigs[k].fn, sigs[k].offset);
        if (hexSigMatches(sigs[k].hex, b, len)) continue;
        // another mod's hook at the start: "e9 rel32" over the first instructions, the rest must still match
        const size_t h = sigs[k].hookable;
        if (h >= 5 && h < len && b[0] == 0xe9 && ghostSigMatchesFrom(sigs[k].hex, b, len, h)) {
            if (hooked) *hooked |= 1u << sigs[k].fn;
            continue;
        }
        return fail("unexpected bytes in", sigs[k].fn, sigs[k].offset);
    }
    const GhostWire* w = ghostWiring(&n);
    for (size_t k = 0; k < n; k++) {
        uint8_t b[5] = {};
        const uintptr_t at = s.fn[w[k].fn] + delta + w[k].offset;
        if (w[k].isCall) {
            if (!rd(at, b, 5, ctx) || b[0] != 0xe8) return fail("no call at", w[k].fn, w[k].offset);
            int32_t rel = 0;
            memcpy(&rel, b + 1, 4);
            if (at + 5 + static_cast<uintptr_t>(rel) != s.fn[w[k].target] + delta) return fail("other call target at", w[k].fn, w[k].offset);
        } else {
            uint32_t v = 0;
            if (!rd(at, b, 4, ctx)) return fail("unreadable", w[k].fn, w[k].offset);
            memcpy(&v, b, 4);
            if (v != static_cast<uint32_t>(s.global[w[k].target] + delta)) return fail("other global at", w[k].fn, w[k].offset);
        }
    }
    return true;
}

// ---- the game's opponent list on the left of a solo race (names and times, my record with its avatar)
// CTrackManiaRaceInterface::UpdatePositions (static, TMNF map symbols, notes play-against.md section 7) rebuilds that list
// from race+0x520 (each ghost's nickname at ghost+0xd0, its time at +0xe8; +0x538, my record, sorted in by time). With
// no opponent ghost it shows made-up medal entries instead (CreateFakeRaceGhost, e.g. "Author medal 0:24.54"). The game
// only calls it when the opponents change: ChallengeMainLoop right after AddSelectedGhosts does
// race->vt[0xe8]() (CTrackManiaRace::GetRaceInterface) -> UpdatePositions(interface); also OnSelectOpponents and
// SwitchToRace. A ghost appended by addRaceGhost is therefore not listed until addRaceGhost does the same call.
// Checked apart from the ghost tables: when this code differs, only the list stays as it was.
enum ListFn : int {
    kUpdatePositions = 0, // CTrackManiaRaceInterface::UpdatePositions() thiscall
    kGetRaceInterface,    // CTrackManiaRace::GetRaceInterface() (race vtable +0xe8), checked as the slot's target
    kMainLoop,            // CTrackMania::ChallengeMainLoop: the game's own call sequence, checked only
    kListFnCount
};
struct ListSpec {
    Game game;
    uintptr_t fn[kListFnCount];
};
// tm-re\scripts\positionsig.py ("ALL OK" 2026-11-25): TMUF by masked byte compare, the wiring in both exes.
inline const ListSpec* findListSpec(Game g) {
    static const ListSpec kSpecs[] = {
        {Game::Tmnf, {0x004c42d0, 0x0047b450, 0x00491080}},
        {Game::Tmuf, {0x004c3f20, 0x0047b2a0, 0x00490e20}},
    };
    for (const ListSpec& s : kSpecs)
        if (s.game == g) return &s;
    return nullptr;
}
constexpr size_t kRaceVtRaceInterface = 0xe8; // CTrackManiaRace vtable slot of GetRaceInterface
constexpr size_t kMainLoopListCall = 0x235a;   // ChallengeMainLoop: call UpdatePositions after AddSelectedGhosts
struct ListSig {
    ListFn fn;
    size_t offset;
    const char* hex;
    size_t hookable; // as GhostSig::hookable
};
inline const ListSig* listSigs(size_t* count) {
    static const ListSig kSigs[] = {
        // race+0xa0 IsKindOf(0x24018000), app+0x418 (challenge type) 1/3/... : the function guards itself
        {kUpdatePositions, 0,
         "55 8b ec 83 e4 f8 6a ff 68 ?? ?? ?? ?? 64 a1 00 00 00 00 50 83 ec 7c 53 55 56 57 a1 ?? ?? ?? ?? 33 c4 50 8d 84 24 "
         "90 00 00 00 64 a3 00 00 00 00 8b f9 8b 8f a0 00 00 00 8b 01 8b 50 10 68 00 80 01 24 ff d2 85 c0 0f 84 ?? ?? ?? ?? "
         "8b cf e8 ?? ?? ?? ?? 8b 80 18 04 00 00 83 f8",
         6},
        {kGetRaceInterface, 0, "8b 01 8b 90 94 00 00 00 ff e2", 0},
        // mov ecx,[esi+0x454] (race) ... call [vt+0x158] ... call [vt+0xe8]; mov ecx,eax; (call UpdatePositions, wiring)
        {kMainLoop, 0x2338, "8b 8e 54 04 00 00 8b 11 8b 82 58 01 00 00 ff d0 8b 8e 54 04 00 00 8b 11 8b 82 e8 00 00 00 ff d0 8b c8", 0},
    };
    *count = sizeof(kSigs) / sizeof(kSigs[0]);
    return kSigs;
}
// Every list signature and the call ChallengeMainLoop+0x235a -> UpdatePositions.
inline bool listCodeOk(const ListSpec& s, uintptr_t delta, ByteReader rd, void* ctx, char* why, size_t whyCap) {
    static const char* const kNames[kListFnCount] = {"UpdatePositions", "GetRaceInterface", "ChallengeMainLoop"};
    auto fail = [&](const char* what, ListFn fn) {
        if (why && whyCap) {
            size_t i = 0;
            for (const char* p = what; *p && i + 1 < whyCap; p++) why[i++] = *p;
            if (i + 1 < whyCap) why[i++] = ' ';
            for (const char* p = kNames[fn]; *p && i + 1 < whyCap; p++) why[i++] = *p;
            why[i] = 0;
        }
        return false;
    };
    size_t n = 0;
    const ListSig* sigs = listSigs(&n);
    for (size_t k = 0; k < n; k++) {
        uint8_t b[128] = {};
        const size_t len = hexSigLen(sigs[k].hex);
        if (!len || len > sizeof(b)) return fail("bad signature of", sigs[k].fn);
        if (!rd(s.fn[sigs[k].fn] + delta + sigs[k].offset, b, len, ctx)) return fail("unreadable", sigs[k].fn);
        if (hexSigMatches(sigs[k].hex, b, len)) continue;
        const size_t h = sigs[k].hookable;
        if (h >= 5 && h < len && b[0] == 0xe9 && ghostSigMatchesFrom(sigs[k].hex, b, len, h)) continue;
        return fail("unexpected bytes in", sigs[k].fn);
    }
    uint8_t c[5] = {};
    const uintptr_t at = s.fn[kMainLoop] + delta + kMainLoopListCall;
    if (!rd(at, c, 5, ctx) || c[0] != 0xe8) return fail("no call in", kMainLoop);
    int32_t rel = 0;
    memcpy(&rel, c + 1, 4);
    if (at + 5 + static_cast<uintptr_t>(rel) != s.fn[kUpdatePositions] + delta) return fail("other call target in", kMainLoop);
    return true;
}
// The race's vtable slot must be the game's GetRaceInterface (another class or a hooked vtable: no call).
inline bool raceInterfaceSlotOk(const ListSpec& s, uintptr_t delta, uintptr_t slot) { return slot == s.fn[kGetRaceInterface] + delta; }

// ---- the decisions (pure)
struct GhostEnv {
    bool specKnown = false;     // TMNF/TMUF exe with a GhostSpec
    bool codeOk = false;        // ghostCodeOk
    bool competitionPatch = false;
    State state = State::Unknown;
    bool raceIs1P = false;      // the race object is a CTrackManiaRace1P (solo, incl. the medal-ghost race)
    int addedThisRace = 0;
};
// Ok when a ghost may be added now.
inline Result ghostGuard(const GhostEnv& e) {
    if (!e.specKnown || !e.codeOk) return Result::NotSupported;
    if (e.competitionPatch) return Result::CompPatch;
    if (e.state == State::NetRace) return Result::WrongState;
    if (e.state != State::SoloRace || !e.raceIs1P) return Result::WrongState;
    if (e.addedThisRace >= kMaxAddedGhosts) return Result::WrongState;
    return Result::Ok;
}

// The replay's map must be the race's map: the game's own check (SetDirectOpponentGhosts) compares the first two ids
// of the challenge identifiers (uid, collection). A missing embedded challenge counts as another map (BuildMergedReplay
// refuses such a replay too).
inline bool sameMapIdent(bool haveRace, const uint32_t race[2], bool haveReplay, const uint32_t replay[2]) {
    if (!haveRace || !haveReplay) return false;
    if (race[0] == 0xffffffffu || race[0] == 0) return false; // no uid id
    return race[0] == replay[0] && race[1] == replay[1];
}

// The ghost with the best race time (a replay can hold several); -1 when none has finished.
inline int pickGhost(const int32_t* raceTimes, int count) {
    int best = -1;
    for (int i = 0; i < count; i++) {
        if (raceTimes[i] <= 0) continue; // -1 = no finish
        if (best < 0 || raceTimes[i] < raceTimes[best]) best = i;
    }
    return best;
}

// Live start only while the run is before its start or running (RaceState 0/1) and its start time is known; after the
// finish the game has stopped its ghosts (DelayedFinishLine -> Ghosts_Stop), so ours waits for the next restart.
inline bool startLive(bool haveInfo, uint32_t raceState, uint32_t startTime) {
    return haveInfo && raceState <= 1 && startTime != 0 && startTime != 0xffffffffu;
}

} // namespace gamectl

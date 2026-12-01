// "Race against a replay" on ESWC, Sunrise and Original: the addresses of the game's own replay path and the pure
// logic around it (code signatures, the frame-by-frame stepping), so both can be unit tested without a game.
//
// The game's path (static, my RE notes, play-against.md section 4): Replays menu > select a
// file > Ok (CTrackManiaMenus::MenuReplay_OnOk copies the selected infos of s_ReplayRecordInfos into the menus'
// buffer and sets the menu result 4) > the app loop merges the replay and shows DialogViewReplay > Play
// (DialogViewReplay_OnPlay writes the dialog result) > the app loop starts the race against the ghost.
// What the Replays menu does when it is entered (ESWC 0x7862e0, TMO 0x877320, Sunrise 0x878e50): clear the "selected"
// flag (+0x2c) of every info, then call the app's replay rescan (ESWC 0x7173b0, TMO 0x820410, Sunrise 0x821f30:
// thiscall on the app, no arguments, RefreshFromDisk of s_ReplayRecordInfos), then rebuild its list.
//
// ChallengeType 7 (static, 2026-12-01; my test 2026-12-01 on ESWC: the race started, but without the ghost). The main
// menu's Replays button (CTrackManiaMenus::MenuReplayEditor, ESWC 0x6a2810, TMO 0x7bb8c0, Sunrise 0x7bcdb0) sets
// ChallengeType 7 (SetChallengeType ESWC 0x730400, TMO 0x823370, Sunrise 0x824f00) before it opens the Replays page.
// Play in the viewer (dialog result 0x18 / 0x12) makes the app loop set the merged replay's map as the app's challenge
// (ESWC state 0x617: SetChallenge 0x710290 -> app+0x11c) and run the play fiber (ESWC 0x6eb540). That fiber reads the
// ChallengeType (ESWC 0x6ee4aa, TMO 0x8045a1, Sunrise 0x8060b1: `cmp [app+type], 7; jne; mov eax, [app+challenge]`):
//   7     -> races the app's challenge (the replay's map) and gives the race the merged replay's ghosts (ESWC 0x6ee68b:
//            race(app+0x140)->SetGhosts(replay(app+0x144)+0x48) 0x6c5840 = race.RaceGhosts +0x6f0; TMO/Sunrise
//            race(app+0x12c)->SetGhosts(replay(app+0x130)+0x40), RaceGhosts +0x420 / +0x474);
//   other -> loads the map of menus.SelectedChallengeInfo again (the map of the last Play Track) and races it without
//            the replay's ghosts. That is what happened: gamectl set ChallengeType 3 (and a race left before had 3).
// So the race against the replay needs ChallengeType 7, as the Replays button sets it; nothing else in the path differs.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "gamectl/gamectl.h"

namespace gamectl {

struct ReplaySpec {
    Game game;
    uintptr_t infos;        // CGameCtnReplayRecordInfo::s_ReplayRecordInfos {count, items, capacity}
    uintptr_t rescan;       // app method: rescans the replay files (thiscall, ecx = app, no arguments)
    uintptr_t refresh;      // the cdecl function the rescan calls (its call target is part of the signature)
    uintptr_t onOk;         // CTrackManiaMenus::MenuReplay_OnOk (thiscall, ecx = menus)
    uintptr_t onPlay;       // CTrackManiaMenus::DialogViewReplay_OnPlay (thiscall, ecx = menus)
    uintptr_t idFn;         // cdecl (CMwId* out, const char* name): the game's name -> id
    bool idFnHasFrame;      // Sunrise: the id function is an SEH wrapper (starts with push -1) instead of the leaf
    size_t appFolders;      // app field the rescan reads (folders object), part of the signature
    size_t menusSelBuf;     // menus: selected-infos buffer count (items +4, capacity +8), written by OnOk
    size_t menusDialogResult;
    size_t menusDialogLayer;
    size_t menusActivePage; // the dialog page DialogViewReplay shows (set by ShowDialog)
    uint32_t playValue;     // dialog result written by DialogViewReplay_OnPlay
    // ChallengeType 7 (see the top of this file)
    uintptr_t typeCheck;      // the play fiber's `cmp dword [esi+appChallengeType], 7; jne rel32; mov eax, [esi+appChallenge]`
    size_t appChallengeType;  // CTrackMania.ChallengeType (the same field Spec::appChallengeType names in gamectl.cpp)
    size_t appChallenge;      // the app's current challenge (SetChallenge writes it; type 7 races it)
    size_t appReplay;         // the merged replay the viewer shows and type 7 takes the ghosts from (read, for the log)
    size_t replayGhosts;      // replay record: Ghosts {count, items}
    size_t raceGhosts;        // CTrackManiaRace1P.RaceGhosts {count, items} (reflection), filled by the type 7 start
};

constexpr int kReplayChallengeType = 7; // what MenuReplayEditor sets; the play fiber races the replay with its ghosts

// Addresses are link addresses (image base 0x400000); the caller adds the ASLR delta.
inline const ReplaySpec* findReplaySpec(Game g) {
    static const ReplaySpec kSpecs[] = {
        // ESWC 1.80 (md5 9ea7f040...)
        {Game::Eswc, 0x00caf544, 0x007173b0, 0x007adb80, 0x00785fc0, 0x007541c0, 0x0041aaf0, false, 0x1f0, 0x2ec, 0x2e0, 0x37c,
         0x3b4, 0x18, 0x006ee4aa, 0x2e8, 0x11c, 0x144, 0x48, 0x6f0},
        // TM Original Online Patch v2 (md5 773733f1...)
        {Game::Original, 0x00bc866c, 0x00820410, 0x0089a490, 0x00877000, 0x00847270, 0x00431e10, false, 0x1b8, 0x260, 0x254,
         0x2f0, 0x328, 0x12, 0x008045a1, 0x2a0, 0x10c, 0x130, 0x40, 0x420},
        // Sunrise Win10 repack (md5 a3b50d37...)
        {Game::Sunrise, 0x00bcd438, 0x00821f30, 0x0089c090, 0x00878b30, 0x00848ee0, 0x00431d00, true, 0x1b8, 0x260, 0x254,
         0x2f0, 0x328, 0x12, 0x008060b1, 0x2a0, 0x10c, 0x130, 0x40, 0x474},
    };
    for (const ReplaySpec& s : kSpecs)
        if (s.game == g) return &s;
    return nullptr;
}

// ---- code signatures: the bytes the replay path relies on, per exe. `delta` = image base - 0x400000.
constexpr size_t kSigMax = 48;
struct Sig {
    uint8_t bytes[kSigMax] = {};
    uint8_t mask[kSigMax] = {}; // 0xff = compare, 0 = free
    size_t len = 0;
    void put(uint8_t b) {
        bytes[len] = b;
        mask[len++] = 0xff;
    }
    void free1() {
        bytes[len] = 0;
        mask[len++] = 0;
    }
    void put32(uint32_t v) {
        for (int i = 0; i < 4; i++) put(static_cast<uint8_t>(v >> (8 * i)));
    }
    void bytesOf(const uint8_t* b, size_t n) {
        for (size_t i = 0; i < n; i++) put(b[i]);
    }
};

inline bool sigMatches(const Sig& s, const uint8_t* got, size_t n) {
    if (n < s.len) return false;
    for (size_t i = 0; i < s.len; i++)
        if (s.mask[i] && s.bytes[i] != got[i]) return false;
    return true;
}

// DialogViewReplay_OnPlay: mov dword [ecx+dialogResult], playValue ; ret
inline Sig sigOnPlay(const ReplaySpec& s) {
    Sig g;
    g.put(0xc7);
    g.put(0x81);
    g.put32(static_cast<uint32_t>(s.menusDialogResult));
    g.put32(s.playValue);
    g.put(0xc3);
    return g;
}

// MenuReplay_OnOk: buffer count = 0, then walks s_ReplayRecordInfos (its absolute addresses are in the code).
inline Sig sigOnOk(const ReplaySpec& s, uintptr_t delta) {
    static const uint8_t head[] = {0x83, 0xec, 0x0c, 0x53, 0x55, 0x33, 0xdb, 0x56, 0x8b, 0xf1, 0x89, 0x9e};
    static const uint8_t mid[] = {0x3b, 0xeb, 0x89, 0x6c, 0x24, 0x14, 0x89, 0x5c, 0x24, 0x0c, 0x0f, 0x86, 0xcd, 0x00, 0x00, 0x00, 0x57, 0xa1};
    Sig g;
    g.bytesOf(head, sizeof(head));
    g.put32(static_cast<uint32_t>(s.menusSelBuf));
    g.put(0x8b);
    g.put(0x2d);
    g.put32(static_cast<uint32_t>(s.infos + delta));
    g.bytesOf(mid, sizeof(mid));
    g.put32(static_cast<uint32_t>(s.infos + 4 + delta));
    return g;
}

// The app's rescan: mov eax,[ecx+folders]; test eax,eax; je +0x10; mov ecx,[ecx+folders+4]; push ecx; push eax;
// call refresh; add esp,8; ret
inline Sig sigRescan(const ReplaySpec& s, uintptr_t delta) {
    Sig g;
    g.put(0x8b);
    g.put(0x81);
    g.put32(static_cast<uint32_t>(s.appFolders));
    static const uint8_t mid[] = {0x85, 0xc0, 0x74, 0x10, 0x8b, 0x89};
    g.bytesOf(mid, sizeof(mid));
    g.put32(static_cast<uint32_t>(s.appFolders + 4));
    g.put(0x51);
    g.put(0x50);
    g.put(0xe8);
    const uint32_t callEnd = static_cast<uint32_t>(s.rescan + delta + g.len + 4);
    g.put32(static_cast<uint32_t>(s.refresh + delta) - callEnd);
    g.put(0x83);
    g.put(0xc4);
    g.put(0x08);
    g.put(0xc3);
    return g;
}

// The play fiber's ChallengeType 7 branch: cmp dword [esi+type], 7; jne rel32; mov eax, dword [esi+challenge]
inline Sig sigTypeCheck(const ReplaySpec& s) {
    Sig g;
    g.put(0x83);
    g.put(0xbe);
    g.put32(static_cast<uint32_t>(s.appChallengeType));
    g.put(static_cast<uint8_t>(kReplayChallengeType));
    g.put(0x0f);
    g.put(0x85);
    for (int i = 0; i < 4; i++) g.free1();
    g.put(0x8b);
    g.put(0x86);
    g.put32(static_cast<uint32_t>(s.appChallenge));
    return g;
}

// The name -> id function: the leaf (mov eax,[esp+8]; test eax,eax; push ebx; mov ebx,[esp+8]) or the SEH wrapper
// (push -1; push handler; mov eax,fs:[0]; push eax).
inline Sig sigIdFn(const ReplaySpec& s) {
    Sig g;
    if (!s.idFnHasFrame) {
        static const uint8_t b[] = {0x8b, 0x44, 0x24, 0x08, 0x85, 0xc0, 0x53, 0x8b, 0x5c, 0x24, 0x08};
        g.bytesOf(b, sizeof(b));
    } else {
        g.put(0x6a);
        g.put(0xff);
        g.put(0x68);
        for (int i = 0; i < 4; i++) g.free1();
        static const uint8_t b[] = {0x64, 0xa1, 0x00, 0x00, 0x00, 0x00, 0x50};
        g.bytesOf(b, sizeof(b));
    }
    return g;
}

// ---- the frame-by-frame run after MenuReplay_OnOk
// 1. WaitViewer: the app merges the replay and shows DialogViewReplay. It is up when the dialog layer is shown, the dialog
//    result is 0 and the page the menus show is the viewer's (page known), or, when the viewer's page could not be
//    found, for a longer time without anything else changing (weak). Then OnPlay is pressed.
// 2. Pressed: the app hides the dialog and starts the race. Done when the layer is hidden or the game left the menus;
//    a dialog that stays gives the press up to two more tries.
enum class ReplayPhase { Idle, WaitViewer, Pressed };
enum class ReplayAction { None, PressPlay, Finished, GiveUp };
enum class ReplayWhy { None, Started, DialogClosed, ViewerTimeout, DialogStuck };

constexpr uint32_t kReplayViewerTimeoutMs = 10000; // merge + load of the replay's map can take seconds
constexpr uint32_t kReplayPressTimeoutMs = 2500;   // after a press the dialog must close within this
constexpr int kReplayStableStrong = 3;             // frames the viewer must be up (page known)
constexpr int kReplayStableWeak = 30;              // frames with the layer shown and result 0 (page unknown)
constexpr int kReplayMaxPresses = 3;

struct ReplayObs {
    uint32_t nowMs = 0;
    bool inMenu = true;      // gamectl::state() is MainMenu
    bool layerShown = false; // dialog layer +0x74 != 0
    int dialogResult = 0;
    bool pageKnown = false;  // the viewer's page was found in the layer
    bool pageIsViewer = false;
};

struct ReplayRun {
    ReplayPhase phase = ReplayPhase::Idle;
    uint32_t startMs = 0, pressMs = 0;
    int frames = 0, stable = 0, presses = 0;
};

inline void replayStart(ReplayRun& r, uint32_t nowMs) {
    r = ReplayRun();
    r.phase = ReplayPhase::WaitViewer;
    r.startMs = nowMs;
}

// One frame. The caller presses OnPlay on PressPlay; Finished / GiveUp end the run (why says which).
inline ReplayAction replayStep(ReplayRun& r, const ReplayObs& o, ReplayWhy* why) {
    if (why) *why = ReplayWhy::None;
    if (r.phase == ReplayPhase::Idle) return ReplayAction::None;
    r.frames++;
    if (r.phase == ReplayPhase::WaitViewer) {
        if (!o.inMenu) { // a race (or anything else) took over before we pressed
            if (why) *why = ReplayWhy::Started;
            r = ReplayRun();
            return ReplayAction::Finished;
        }
        if (o.nowMs - r.startMs > kReplayViewerTimeoutMs) {
            if (why) *why = ReplayWhy::ViewerTimeout;
            r = ReplayRun();
            return ReplayAction::GiveUp;
        }
        const bool up = o.layerShown && o.dialogResult == 0 && (!o.pageKnown || o.pageIsViewer);
        r.stable = up ? r.stable + 1 : 0;
        if (r.stable >= (o.pageKnown ? kReplayStableStrong : kReplayStableWeak)) {
            r.phase = ReplayPhase::Pressed;
            r.presses = 1;
            r.pressMs = o.nowMs;
            r.stable = 0;
            return ReplayAction::PressPlay;
        }
        return ReplayAction::None;
    }
    // Pressed
    if (!o.inMenu) {
        if (why) *why = ReplayWhy::Started;
        r = ReplayRun();
        return ReplayAction::Finished;
    }
    if (!o.layerShown) {
        if (why) *why = ReplayWhy::DialogClosed;
        r = ReplayRun();
        return ReplayAction::Finished;
    }
    if (o.nowMs - r.pressMs > kReplayPressTimeoutMs) {
        if (r.presses >= kReplayMaxPresses) {
            if (why) *why = ReplayWhy::DialogStuck;
            r = ReplayRun();
            return ReplayAction::GiveUp;
        }
        r.presses++;
        r.pressMs = o.nowMs;
        return ReplayAction::PressPlay;
    }
    return ReplayAction::None;
}

// ---- after the press: does the race get the replay's ghosts? (log only)
// Watches the race that follows for its RaceGhosts count: Ghosts as soon as the count is > 0, NoGhosts when the race ran
// kGhostWatchRaceMs without one, Left when the race ended first, NoRace when no race came within kGhostWatchMs.
enum class GhostWatchWhy { None, RaceUp, Ghosts, NoGhosts, Left, NoRace };
constexpr uint32_t kGhostWatchMs = 30000;     // from the press to the race (the map loads in between)
constexpr uint32_t kGhostWatchRaceMs = 15000; // in the race (the type 7 start sets the ghosts before the countdown)

struct GhostWatch {
    bool active = false;
    bool raceSeen = false;
    uint32_t startMs = 0, raceMs = 0;
};

inline void ghostWatchStart(GhostWatch& w, uint32_t nowMs) {
    w = GhostWatch();
    w.active = true;
    w.startMs = nowMs;
}

// One frame: inRace = a solo race is there, ghosts = its RaceGhosts count (-1 unreadable). Returns what to log;
// Ghosts / NoGhosts / Left / NoRace end the watch.
inline GhostWatchWhy ghostWatchStep(GhostWatch& w, uint32_t nowMs, bool inRace, int ghosts) {
    if (!w.active) return GhostWatchWhy::None;
    if (!inRace) {
        if (w.raceSeen) {
            w = GhostWatch();
            return GhostWatchWhy::Left;
        }
        if (nowMs - w.startMs > kGhostWatchMs) {
            w = GhostWatch();
            return GhostWatchWhy::NoRace;
        }
        return GhostWatchWhy::None;
    }
    if (ghosts > 0) {
        w = GhostWatch();
        return GhostWatchWhy::Ghosts;
    }
    if (!w.raceSeen) {
        w.raceSeen = true;
        w.raceMs = nowMs;
        return GhostWatchWhy::RaceUp;
    }
    if (nowMs - w.raceMs > kGhostWatchRaceMs) {
        w = GhostWatch();
        return GhostWatchWhy::NoGhosts;
    }
    return GhostWatchWhy::None;
}

// A GBX file of a replay class (ESWC/Sunrise/Original: 0x2403F000 for race replays, 0x2407E000 for the others).
// `head` = the first 13 bytes of the file.
inline bool isReplayGbxHead(const uint8_t* head, size_t n) {
    if (n < 13 || memcmp(head, "GBX", 3) != 0) return false;
    const uint32_t cls = head[9] | (head[10] << 8) | (head[11] << 16) | (static_cast<uint32_t>(head[12]) << 24);
    return cls == 0x2403F000u || cls == 0x2407E000u;
}

} // namespace gamectl

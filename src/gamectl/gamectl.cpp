#include "gamectl/gamectl.h"

#include <windows.h>
#include <shlobj.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include <vector>

#include "core/gbx.h"
#include "gamectl/gamectl_ghost.h"
#include "gamectl/gamectl_pick.h"
#include "gamectl/gamectl_replay.h"
#include "reflect/reflect.h"

namespace gamectl {
namespace {

// What the "Play Track > Solo" path and the race quit button touch, per exe. Found with Ghidra and the
// engine's reflection tables; see tm-modding-knowledge games/tmn-eswc, games/tm-sunrise, games/tmnf, games/tmuf.
//
// Solo play on ESWC/Sunrise/Original (the game's own path, checked statically 2026-11-12): Play > "Play Track"
// (CTrackManiaMenus::MenuPlayChallenge_Solo) sets ChallengeType 3 and the menu mode, then opens the track browser.
// Activating a map there (ESWC 0x6a01e0, Sunrise 0x7bbf90, Original 0x7baaa0, the browser's event-3 handler) stores
// the info in SelectedChallengeInfo and sets the menu result to 1. The menu fiber (ESWC 0x7887b0, Sunrise 0x87b060)
// returns that result to the app loop (ESWC 0x6e65f0, Sunrise 0x800070); result 1 starts the play fiber (ESWC
// 0x6eb540), which loads SelectedChallengeInfo's file (info+0x14, class 0x24003000). The result is read the same
// way on every menu page, so the main menu works too. The chosen-infos buffer is only read for ChallengeType 10
// (playlists), and MenuChooseChallenge_OnOk's ESWC result 0xf (ChallengeType not 10/11) is not handled by the app
// loop at all: it goes back to the menu and reopens the page of the menu mode (0x13 = the track browser).
struct Spec {
    Game game;
    const char* name;
    uint32_t timestamp;
    uintptr_t app;           // global CGameCtnApp* (stored by its constructor / CGameApp::s_TheGame)
    uintptr_t infos;         // CGameCtnChallengeInfo::s_ChallengeInfos {count, items, capacity}
    uintptr_t refresh;       // CGameCtnChallengeInfo::RefreshFromDisk
    int refreshArgs;         // 3: cdecl(folders*, 0, 0) (ESWC/Sunrise); 2: cdecl(const folders&, nullptr) (Forever)
    bool foldersEmbedded;    // folders object inside the app (Forever) instead of a pointer field
    size_t appFolders;
    uintptr_t sortByName;    // CGameCtnChallengeInfo::SortByName (cdecl, no args)
    size_t appChallengeType; // CTrackMania.ChallengeType (reflection name), set to 3 like MenuPlayChallenge_Solo
    size_t appMenus;         // CTrackMania.MenuManager
    size_t menusApp;         // back pointer menus -> app
    size_t menusSelected;    // CTrackManiaMenus.SelectedChallengeInfo (Forever: the info LaunchManiaCodeAction sets)
    size_t menusMode;        // menu mode = page shown when the menu fiber starts again; 0 = none
    int modeValue;
    size_t menusResult;      // menu result the menu fiber hands to the app loop
    int resultValue;         // 1 = play SelectedChallengeInfo
    size_t appRace;          // current race (CTrackMania.Races in ESWC/Sunrise, SetRace field in Forever)
    uintptr_t quitButton;    // CTrackManiaRace::ButtonQuitOnClick (thiscall, no args)
    const wchar_t* tracksRoot; // L"exe" = <exe dir>\GameData, L"docs" = Documents\TrackMania (Forever default)
};

const Spec kSpecs[] = {
    // TMN ESWC unofficial 1.80, sha256 983bd127...; MenuPlayChallenge_Solo 0x69f8b0 (mode 0x13), browser play 0x6a01e0
    {Game::Eswc, "TrackMania Nations ESWC 1.80", 0x5ce7272f, 0x00caee50, 0x00caed34, 0x00703990, 3, false, 0x1f0,
     0x00703b00, 0x2e8, 0x104, 0x374, 0x47c, 0x3e4, 0x13, 0x2e4, 1, 0x2f0, 0x006db380, L"exe"},
    // TM Sunrise Win10 repack, sha256 e59dfc7e...; MenuPlayChallenge_Solo 0x7bb660 (mode 2), browser play 0x7bbf90
    {Game::Sunrise, "TrackMania Sunrise (Win10 repack)", 0x5cc8f0cf, 0x00bcce50, 0x00bcd1e8, 0x0085fce0, 3, false,
     0x1b8, 0x0085fe50, 0x2a0, 0x104, 0x2e8, 0x3d4, 0x354, 2, 0x258, 1, 0x2a8, 0x007ed580, L"exe"},
    // TM Original, Online Patch v2 community exe, sha256 75e129d7...: Sunrise's code with the same menu, app and race
    // offsets (compared instruction by instruction); MenuPlayChallenge_Solo 0x7ba170, browser play 0x7baaa0,
    // SetChallengeType 0x823370 (trackmania-internals games/tm-original). Static, not run yet.
    {Game::Original, "TrackMania Original (Online Patch v2)", 0x5d337477, 0x00bc8084, 0x00bc841c, 0x0085e0a0, 3, false,
     0x1b8, 0x0085e210, 0x2a0, 0x104, 0x2e8, 0x3d4, 0x354, 2, 0x258, 1, 0x2a8, 0x007ebb00, L"exe"},
    // TMNF (map symbols): CTrackManiaMenus::LaunchManiaCodeAction 0x4fb950 plays a file this way
    // (menus+0x13c = info, SetChallengeType(3), menus+0x704 = 1). The host plays Forever maps through
    // src/host/game/forever.cpp now; the fields stay for state() and returnToMenu().
    {Game::Tmnf, "TrackMania Nations Forever", 0x4d431494, 0x00d68c44, 0x00d69120, 0x005cf100, 2, true, 0x148,
     0x005cdde0, 0x418, 0x194, 0x784, 0x13c, 0, 0, 0x704, 1, 0x454, 0x0047b290, L"docs"},
    // TMUF: same classes and offsets as TMNF (reflection tables identical), functions ported with fnmatch
    {Game::Tmuf, "TrackMania United Forever", 0x4b9e8add, 0x00d6a2a4, 0x00d6a780, 0x005cf2a0, 2, true, 0x148,
     0x005cdf70, 0x418, 0x194, 0x784, 0x13c, 0, 0, 0x704, 1, 0x454, 0x0047b0e0, L"docs"},
};

// Leaving a solo race on ESWC, Sunrise and Original (static, 2026-11-13; TMNF/TMUF keep ButtonQuitOnClick).
// CTrackManiaRace::ButtonQuitOnClick only sets the race's result (race+0x14, setter ESWC 0x71e040) to 2, and the app
// loop (ESWC 0x6ed9f2) handles result 2 of a ChallengeType 3 race by going back to the CTrackManiaEditorPuzzle that
// every solo race runs under (0x6eedc8 -> 0x6ebd30): the player lands in the editor and the menu only comes after he
// leaves it. Esc in a race (the race's input handler, ESWC 0x6d7147, Sunrise 0x7ea1a2, Original 0x7e8802) sets result
// 0xb (ESWC) / 0xa (Sunrise, Original) instead; the app answers with CTrackManiaMenus::DialogQuitRace, and its Quit
// button (DialogQuitRace_OnQuit: hide the dialog layer, dialog result 0x10 / 0xe) makes the app leave to the menu
// (ESWC 0x6edd9f -> 0x6f0770). returnToMenu() does the same: result = Esc, and once the dialog layer is up, the
// Quit button's own handler.
//
// TMNF/TMUF (static, 2026-11-26; TMNF map symbols, TMUF by byte pattern): the same Esc > Quit path. Esc in a race
// (TMNF 0x47dfec, TMUF 0x47dddc) calls CTrackManiaRace::OnQuitRace(0xf) (TMNF 0x47c8c0, TMUF 0x47c6c0). It sets
// CGameRace::Status (race+0x50, setter TMNF 0x5dd960, TMUF 0x5dda30) to 0xf when no status is pending and the
// ChallengeType (app+0x418) is 1, 3, 7, 8, 9, 0xa, 0xc, 0xd or 0xe; any other type gets status 2 (ButtonQuitOnClick,
// the puzzle editor, see returnToMenu). CTrackMania::ChallengeMainLoop (TMNF 0x49249b, TMUF 0x49223b) answers status
// 0xf of a type other than 7/8 with CTrackManiaMenus::DialogQuitRace (TMNF 0x4c9930, TMUF 0x4c9570); its Quit button
// (DialogQuitRace_OnQuit, TMNF 0x4c6920, TMUF 0x4c62a0: HideDialogs, then dialog result 0x22 at menus+0x700) makes
// the loop leave to the menu (TMNF 0x492596 -> 0x4968c1). The dialog menu is menus+0x78c, shown while its +0xb0 != 0
// (CGameCtnApp::HideDialogs, TMNF 0x5e6d50, TMUF 0x5e6e60). This is what the player's own Esc > Quit does.
struct QuitSpec {
    Game game;
    uint32_t escResult;       // race result of Esc
    uintptr_t dialogQuit;     // CTrackManiaMenus::DialogQuitRace_OnQuit (thiscall, menus)
    size_t menusDialogResult; // the menus' dialog result, written by OnQuit
    size_t menusDialogLayer;  // the menus' dialog layer; layer+layerShown != 0 while it is shown (ESWC 0x716dd0)
    size_t raceResult;        // the race's result (ESWC race+0x14; Forever CGameRace::Status, race+0x50)
    size_t layerShown;
    bool forever;             // TMNF/TMUF: only ChallengeType 1 and 3, never over a pending status
};
const QuitSpec kQuitSpecs[] = {
    {Game::Eswc, 0xb, 0x0074d4a0, 0x2e0, 0x37c, 0x14, 0x74, false},     // reflection: DialogQuitRace_OnQuit 0x74d4a0
    {Game::Sunrise, 0xa, 0x008437f0, 0x254, 0x2f0, 0x14, 0x74, false},  // reflection: DialogQuitRace_OnQuit 0x8437f0
    {Game::Original, 0xa, 0x00841b80, 0x254, 0x2f0, 0x14, 0x74, false}, // same bytes as Sunrise's (pattern), no reflection dump
    {Game::Tmnf, 0xf, 0x004c6920, 0x700, 0x78c, 0x50, 0xb0, true},      // map: DialogQuitRace_OnQuit 0x4c6920
    {Game::Tmuf, 0xf, 0x004c62a0, 0x700, 0x78c, 0x50, 0xb0, true},      // TMNF's bytes (pattern)
};
constexpr size_t kLayerShown = 0x74; // ESWC/Sunrise/Original dialog layer (replay path)

// CConstructionChallengeInfo+0x14: the info's CSystemFidFile (Build 0x702a60 / 0x85ede0 / 0x85d1a0 look infos up by
// it, RefreshFromDisk drops infos whose file is gone, the play fiber loads it). Same in ESWC, Sunrise, Original.
constexpr size_t kInfoFid = 0x14;
// CSystemFidFile.FileName {u32 length, char* text} (reflection offset 88 in ESWC and Sunrise; the same {length,
// text} layout as the info's Password at +0x6c that the play fiber reads).
constexpr int kFidFileNameDefault = 0x58;
// CConstructionChallengeInfo.Kind (reflection, logged only; 7 survives a rescan without a file).
constexpr int kInfoKindDefault = 0x60;

struct Buffer {
    uint32_t count;
    void** items;
    uint32_t capacity;
};

const Spec* g_spec = nullptr;
Game g_game = Game::Unknown;
LogFn g_log = nullptr;
wchar_t g_lastPath[MAX_PATH] = {};
void* g_lastCollection = nullptr; // last environment collection seen in the menus (Sunrise, Original)
bool g_experimental = false;
// Image base minus the link base 0x400000: TMLoader's TmForever 2.12.0 is relocated (ASLR), 2.12.0-compat and the
// original exes load at 0x400000 (delta 0). Every link address of a Spec is moved by it.
uintptr_t g_delta = 0;
inline uintptr_t A(uintptr_t link) { return link + g_delta; }

void logf(const char* fmt, ...) {
    if (!g_log) return;
    char buf[768];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(buf);
}

template <typename T> bool readAt(const void* base, size_t off, T* out) {
    __try {
        *out = *reinterpret_cast<const T*>(static_cast<const char*>(base) + off);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool writeAt(void* base, size_t off, int v) {
    __try {
        *reinterpret_cast<int*>(static_cast<char*>(base) + off) = v;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void* appPtr() {
    void* app = nullptr;
    if (!g_spec || !readAt(reinterpret_cast<const void*>(A(g_spec->app)), 0, &app)) return nullptr;
    return app;
}

// A field of `obj` (the given offset first, then a scan of the first 0x800 bytes) that holds an engine object
// of the class `kind` (or a subclass).
void* fieldOfKind(void* obj, size_t hint, const char* kind) {
    void* p = nullptr;
    if (hint && readAt(obj, hint, &p) && p && reflect::isKindOf(reflect::classOfObject(p), kind)) return p;
    for (size_t off = 0; off < 0x800; off += 4) {
        if (off == hint) continue;
        if (readAt(obj, off, &p) && p && reinterpret_cast<uintptr_t>(p) > 0x10000 &&
            reflect::isKindOf(reflect::classOfObject(p), kind)) {
            // once per class and place (tick() reads the race every frame while leaving)
            static char logged[8][48];
            static int nLogged = 0;
            char key[48];
            _snprintf_s(key, _TRUNCATE, "%s+%X", kind, (unsigned)off);
            bool seen = false;
            for (int i = 0; i < nLogged && !seen; i++) seen = strcmp(logged[i], key) == 0;
            if (hint && !seen) {
                logf("gamectl: %s found at +0x%X instead of +0x%X", kind, (unsigned)off, (unsigned)hint);
                if (nLogged < 8) strcpy_s(logged[nLogged++], key);
            }
            return p;
        }
    }
    return nullptr;
}

void* menusPtr(void* app) {
    void* menus = fieldOfKind(app, g_spec ? g_spec->appMenus : 0, "CTrackManiaMenus");
    void* back = nullptr;
    if (menus && g_spec && !(readAt(menus, g_spec->menusApp, &back) && back == app)) {
        logf("gamectl: menus %p does not point back to the app at +0x%X", menus, (unsigned)g_spec->menusApp);
        return nullptr;
    }
    return menus;
}

void* racePtr(void* app) {
    void* race = nullptr;
    // A race field that is null is normal (no race); only scan when the hinted field holds something else.
    if (g_spec && readAt(app, g_spec->appRace, &race) && !race) return nullptr;
    return fieldOfKind(app, g_spec ? g_spec->appRace : 0, "CTrackManiaRace");
}

bool startsWith(const char* s, const char* prefix) { return s && strncmp(s, prefix, strlen(prefix)) == 0; }

bool tracksDir(wchar_t* out, size_t cap) {
    wchar_t base[MAX_PATH] = {};
    const bool docs = g_spec && wcscmp(g_spec->tracksRoot, L"docs") == 0 && !wcsstr(GetCommandLineW(), L"/useexedir");
    if (docs) {
        if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, base))) return false;
        swprintf_s(out, cap, L"%s\\TrackMania\\Tracks\\Challenges\\Downloaded\\_Horizon\\", base);
    } else {
        DWORD n = GetModuleFileNameW(nullptr, base, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return false;
        wchar_t* slash = wcsrchr(base, L'\\');
        if (!slash) return false;
        slash[1] = 0;
        swprintf_s(out, cap, L"%sGameData\\Tracks\\Challenges\\Downloaded\\_Horizon\\", base);
    }
    return true;
}

bool makeDirs(const wchar_t* dir) {
    wchar_t tmp[MAX_PATH];
    wcscpy_s(tmp, dir);
    for (wchar_t* p = tmp + 3; *p; p++) {
        if (*p == L'\\') {
            *p = 0;
            CreateDirectoryW(tmp, nullptr);
            *p = L'\\';
        }
    }
    return GetFileAttributesW(dir) != INVALID_FILE_ATTRIBUTES;
}

// The info list as raw pointers (SEH-guarded: the game owns the buffer). -1 on an exception.
int infoCount(uintptr_t list) {
    __try {
        return static_cast<int>(reinterpret_cast<Buffer*>(list)->count);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
int copyInfos(uintptr_t list, void** out, uint32_t cap) {
    __try {
        Buffer* infos = reinterpret_cast<Buffer*>(list);
        const uint32_t n = infos->count < cap ? infos->count : cap;
        for (uint32_t i = 0; i < n; i++) out[i] = infos->items[i];
        return static_cast<int>(n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
bool snapshotInfos(std::vector<void*>& v, uintptr_t list) {
    const int n = infoCount(list);
    if (n < 0 || n > 1000000) return false;
    v.assign(static_cast<size_t>(n) + 64, nullptr);
    const int got = copyInfos(list, v.data(), static_cast<uint32_t>(v.size()));
    if (got < 0) return false;
    v.resize(static_cast<size_t>(got));
    return true;
}

// RefreshFromDisk + SortByName, the game's own rescan of its track folders. One call per play_map_file.
bool refreshInfos(void* app) {
    __try {
        void* folders = g_spec->foldersEmbedded ? static_cast<char*>(app) + g_spec->appFolders
                                                 : *reinterpret_cast<void**>(static_cast<char*>(app) + g_spec->appFolders);
        if (g_spec->refreshArgs == 3)
            reinterpret_cast<void(__cdecl*)(void*, int, int)>(A(g_spec->refresh))(folders, 0, 0);
        else
            reinterpret_cast<void(__cdecl*)(void*, void*)>(A(g_spec->refresh))(folders, nullptr);
        reinterpret_cast<void(__cdecl*)()>(A(g_spec->sortByName))();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("gamectl: exception 0x%08X while rescanning the track folders", GetExceptionCode());
        return false;
    }
}

// Offset of an info's gold time (ms): reflection ("GoldTime" of CConstructionChallengeInfo on ESWC/Sunrise/
// Original, CGameCtnChallengeInfo on Forever), else the dumped offsets 88 / 100.
int goldOffset() {
    int off = reflect::offsetOf("CConstructionChallengeInfo", "GoldTime");
    if (off < 0) off = reflect::offsetOf("CGameCtnChallengeInfo", "GoldTime");
    if (off < 0 && g_spec) off = (g_spec->game == Game::Tmnf || g_spec->game == Game::Tmuf) ? 100 : 88;
    return off;
}

// Offsets read from the reflection when it has them (the static table is the fallback).
int fidFileNameOffset() {
    const int off = reflect::offsetOf("CSystemFidFile", "FileName");
    return off >= 0 ? off : kFidFileNameDefault;
}
int infoKindOffset() {
    const int off = reflect::offsetOf("CConstructionChallengeInfo", "Kind");
    return off >= 0 ? off : kInfoKindDefault;
}

// File name of an info's CSystemFidFile (info+0x14 -> FileName). False if the info has no file, the pointer is not
// a CSystemFidFile or the text is unreadable. Read only, SEH-guarded.
bool copyText(const char* src, uint32_t len, char* out) {
    __try {
        memcpy(out, src, len);
        out[len] = 0;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// CSystemFidFile.FileName is a wide string (reflection type 0x29, the type of CConstructionChallenge.ChallengeName,
// which the host reads as {length, wchar_t*}; ESWC 1.80 member entry 0x00c08588). Read as 8-bit text it gave the
// first letter only ("H"): no info ever matched the copy's name ("176 of 205 infos have a readable file name, 0 match",
// ESWC log 2026-11-12). Read wide; a text that is not UTF-16 (no zero high bytes) is taken as 8-bit.
bool copyWide(const wchar_t* src, uint32_t len, wchar_t* out) {
    __try {
        memcpy(out, src, len * sizeof(wchar_t));
        out[len] = 0;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool infoFileName(void* info, int nameOff, char* out, size_t cap) {
    void* fid = nullptr;
    if (!info || !readAt(info, kInfoFid, &fid) || reinterpret_cast<uintptr_t>(fid) < 0x10000) return false;
    if (reflect::ready() && !reflect::isKindOf(reflect::classOfObject(fid), "CSystemFidFile")) return false;
    uint32_t len = 0;
    const void* text = nullptr;
    if (!readAt(fid, static_cast<size_t>(nameOff), &len) || !readAt(fid, static_cast<size_t>(nameOff) + 4, &text)) return false;
    if (!text || len == 0 || len >= cap || len >= MAX_PATH) return false;
    wchar_t wide[MAX_PATH + 1];
    if (copyWide(static_cast<const wchar_t*>(text), len, wide)) {
        // 8-bit text read as UTF-16 packs two letters per unit (>= 0x2020); a file name's first letter is < 0x100
        bool utf16 = wide[0] < 0x100;
        for (uint32_t i = 0; i < len && utf16; i++)
            if (wide[i] == 0) utf16 = false;
        if (utf16) {
            const int n = WideCharToMultiByte(CP_ACP, 0, wide, static_cast<int>(len), out, static_cast<int>(cap) - 1, nullptr, nullptr);
            if (n > 0) {
                out[n] = 0;
                return true;
            }
        }
    }
    return copyText(static_cast<const char*>(text), len, out);
}

// The game's own "play the selected map" (see the comment above kSpecs): SelectedChallengeInfo = info,
// ChallengeType 3 (solo), menu mode as MenuPlayChallenge_Solo sets it, menu result 1. The menu fiber hands the
// result to the app loop within the next frames.
// Sunrise and Original: the race start (Original 0x806263, Sunrise the same bytes) reads the menus' selected
// environment collection, CTrackManiaMenus+0x288, and dereferences +0x8C of it without a null check. The game sets
// it in the collection grid (Original 0x7B5DA0: [menus+0x34C][index], the collections the menu lists, count at
// +0x348) and the menus' constructor clears it; a map started through SelectedChallengeInfo skips the grid. With
// the field empty the game crashed in the race start (crash dump 2026-11-22: read of 0x0000008C at 0x0080D410,
// called from 0x00806292). Any collection works there (maps of other environments loaded fine with the one the
// menu last had), so an empty field gets the last one seen, else the first one the menu lists. Right after the
// game starts the field and the list are both empty and maps still load; then nothing is changed.
constexpr size_t kMenusCollection = 0x288;
// Two lists of the same collection pointers: the grid's (+0x348 count, +0x34C items; filled when the collection page
// is built, Original 0x7B5290 copies it item by item from) the menus' own list (+0x248 count, +0x24C items).
struct CollectionList { size_t count, items; const char* name; };
constexpr CollectionList kCollectionLists[] = {{0x348, 0x34C, "the grid"}, {0x248, 0x24C, "the menus' list"}};

int listCount(void* menus, const CollectionList& l, void*** items) {
    int count = 0;
    *items = nullptr;
    if (!readAt(menus, l.count, &count) || !readAt(menus, l.items, items) || !*items || count <= 0 || count > 64) return 0;
    return count;
}

void* listItem(void** items, int i) {
    void* c = nullptr;
    return readAt(items, static_cast<size_t>(i) * sizeof(void*), &c) ? c : nullptr;
}

bool ensureCollection(void* menus) {
    if (!g_spec || (g_spec->game != Game::Sunrise && g_spec->game != Game::Original)) return true;
    void* cur = nullptr;
    if (!readAt(menus, kMenusCollection, &cur)) return false;
    if (cur) {
        g_lastCollection = cur;
        return true;
    }
    void* pick = nullptr;
    char how[96] = "";
    int counts[2] = {};
    for (int li = 0; li < 2; li++) {
        void** items = nullptr;
        counts[li] = listCount(menus, kCollectionLists[li], &items);
        for (int i = 0; i < counts[li] && !pick && g_lastCollection; i++)
            if (listItem(items, i) == g_lastCollection) {
                pick = g_lastCollection;
                _snprintf_s(how, _TRUNCATE, "the last one seen (in %s)", kCollectionLists[li].name);
            }
    }
    for (int li = 0; li < 2 && !pick; li++) {
        void** items = nullptr;
        const int n = listCount(menus, kCollectionLists[li], &items);
        for (int i = 0; i < n && !pick; i++)
            if (void* c = listItem(items, i)) {
                pick = c;
                _snprintf_s(how, _TRUNCATE, "item %d of %s", i, kCollectionLists[li].name);
            }
    }
    if (!pick && g_lastCollection) {
        pick = g_lastCollection;
        _snprintf_s(how, _TRUNCATE, "the last one seen (no list has items)");
    }
    if (!pick) {
        // nothing to fill it with: the map starts as before (the first map after the game starts loads fine)
        logf("gamectl: the menu has no environment collection selected (menus+0x288 empty; grid %d, menus' list %d "
             "items), none to set: starting the map as it is", counts[0], counts[1]);
        return true;
    }
    __try {
        *reinterpret_cast<void**>(static_cast<char*>(menus) + kMenusCollection) = pick;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return true;
    }
    logf("gamectl: the menu had no environment collection selected (menus+0x288 empty; grid %d, menus' list %d items): "
         "set to %p, %s", counts[0], counts[1], pick, how);
    return true;
}

bool setMenuToPlay(void* app, void* menus, void* info) {
    if (!ensureCollection(menus)) return false;
    __try {
        char* m = static_cast<char*>(menus);
        *reinterpret_cast<void**>(m + g_spec->menusSelected) = info;
        *reinterpret_cast<int*>(static_cast<char*>(app) + g_spec->appChallengeType) = 3;
        if (g_spec->menusMode) *reinterpret_cast<int*>(m + g_spec->menusMode) = g_spec->modeValue;
        *reinterpret_cast<int*>(m + g_spec->menusResult) = g_spec->resultValue;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("gamectl: exception 0x%08X while setting the menu", GetExceptionCode());
        return false;
    }
}

const QuitSpec* quitSpec() {
    for (const QuitSpec& q : kQuitSpecs)
        if (g_spec && q.game == g_spec->game) return &q;
    return nullptr;
}

bool bytesAt(uintptr_t addr, uint8_t* out, size_t n) {
    __try {
        memcpy(out, reinterpret_cast<const void*>(addr), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The code the quit path relies on, byte for byte: ButtonQuitOnClick = push 2; call setter (setter: mov eax,
// [esp+4]; cmp [ecx+14h], eax), DialogQuitRace_OnQuit = push esi; mov esi, ecx; call close; mov [esi+result], code;
// pop esi; ret.
bool quitCodeOk(const QuitSpec& q, const char** why) {
    uint8_t b[20] = {};
    if (!bytesAt(A(g_spec->quitButton), b, 8) || b[0] != 0x6a || b[1] != 0x02 || b[2] != 0xe8 || b[7] != 0xc3) {
        *why = "ButtonQuitOnClick";
        return false;
    }
    int32_t rel = 0;
    memcpy(&rel, b + 3, 4);
    const uintptr_t setter = A(g_spec->quitButton) + 7 + rel;
    const uint8_t kSetter[] = {0x8b, 0x44, 0x24, 0x04, 0x39, 0x41, static_cast<uint8_t>(q.raceResult)};
    uint8_t s[sizeof(kSetter)] = {};
    if (!bytesAt(setter, s, sizeof(s)) || memcmp(s, kSetter, sizeof(s)) != 0) {
        *why = "the race result setter";
        return false;
    }
    uint32_t off = 0;
    if (!bytesAt(A(q.dialogQuit), b, 20) || b[0] != 0x56 || b[1] != 0x8b || b[2] != 0xf1 || b[3] != 0xe8 || b[8] != 0xc7 ||
        b[9] != 0x86 || b[18] != 0x5e || b[19] != 0xc3) {
        *why = "DialogQuitRace_OnQuit";
        return false;
    }
    memcpy(&off, b + 10, 4);
    if (off != q.menusDialogResult) {
        *why = "the dialog result offset";
        return false;
    }
    return true;
}

bool writeRaceResult(const QuitSpec& q, void* race, uint32_t v) {
    __try {
        *reinterpret_cast<uint32_t*>(static_cast<char*>(race) + q.raceResult) = v;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool pressDialogQuit(const QuitSpec& q, void* menus) {
    __try {
        reinterpret_cast<void(__thiscall*)(void*)>(A(q.dialogQuit))(menus);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("gamectl: exception 0x%08X in DialogQuitRace_OnQuit", GetExceptionCode());
        return false;
    }
}

// A returnToMenu() in progress (tick() finishes it).
struct Leaving {
    bool active = false;
    void* race = nullptr;
    DWORD start = 0;
    int frames = 0, presses = 0, lastPress = -100;
} g_leave;
constexpr DWORD kLeaveTimeoutMs = 6000;

// The value the quit dialog's Quit button writes (the imm32 of DialogQuitRace_OnQuit's mov), 0 unknown.
uint32_t quitDialogValue() {
    const QuitSpec* q = quitSpec();
    const char* why = "";
    uint8_t b[20] = {};
    if (!q || !quitCodeOk(*q, &why) || !bytesAt(A(q->dialogQuit), b, sizeof(b))) return 0;
    uint32_t v = 0;
    memcpy(&v, b + 14, 4);
    return v;
}

// Since when the main menu is up (tick() follows the state once a frame). 2026-11-27 fix: the start time was stored
// as GetTickCount() | 1, one ms in the future on even ticks, so the age wrapped to 4294967295 ms and the wait was skipped.
bool g_inMenu = false;
DWORD g_menuSince = 0;
constexpr DWORD kMenuSettleMs = 500;
DWORD menuSettledMs() {
    if (!g_inMenu) return 0;
    const DWORD now = GetTickCount();
    return now >= g_menuSince ? now - g_menuSince : 0;
}

// Unknown exe (another version of a known game): log what the reflection finds, so one run is enough
// to fill in a Spec. Changes nothing in the game.
void discover() {
    if (!reflect::ready()) {
        logf("gamectl: discovery: no class registry found");
        return;
    }
    const char* names[] = {"CGameApp", "CGameCtnApp", "CTrackMania", "CTrackManiaMenus", "CTrackManiaRace",
                           "CTrackManiaRace1P", "CGameCtnChallengeInfo", "CGameCtnChallenge"};
    for (const char* n : names) {
        const reflect::ClassInfo* c = reflect::findClass(n);
        logf("gamectl: discovery: class %s %s (id %08X, %u members)", n, c ? "found" : "missing",
             c ? reflect::classId(c) : 0, c ? (unsigned)reflect::paramCount(c) : 0);
    }
    const char* members[][2] = {{"CTrackMania", "ChallengeType"}, {"CTrackMania", "MenuManager"},
                                {"CTrackMania", "Races"},         {"CTrackMania", "Editor"},
                                {"CTrackManiaRace", "Game"},      {"CTrackManiaMenus", "ChallengeInfosAll"}};
    for (auto& m : members)
        logf("gamectl: discovery: %s.%s offset %d", m[0], m[1], reflect::offsetOf(m[0], m[1]));
    const char* methods[][2] = {{"CTrackManiaRace", "ButtonQuitOnClick"},
                                {"CTrackManiaMenus", "MenuPlayChallenge_Solo"},
                                {"CTrackManiaMenus", "MenuChooseChallenge_OnOk"},
                                {"CTrackManiaMenus", "MenuPlayChallenge_OnOk"}};
    for (auto& m : methods) logf("gamectl: discovery: %s::%s at %p", m[0], m[1], reflect::methodOf(m[0], m[1]));
    // App global: a pointer in the exe's writable sections to an object of class CTrackMania.
    auto* base = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    int found = 0;
    for (unsigned s = 0; s < nt->FileHeader.NumberOfSections && found < 5; s++, sec++) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_WRITE)) continue;
        const uint8_t* p = base + sec->VirtualAddress;
        for (size_t i = 0; i + 4 <= sec->Misc.VirtualSize && found < 5; i += 4) {
            void* obj = nullptr;
            if (!readAt(p, i, &obj) || reinterpret_cast<uintptr_t>(obj) < 0x10000) continue;
            if (reflect::isKindOf(reflect::classOfObject(obj), "CTrackMania")) {
                logf("gamectl: discovery: app candidate global %p -> %p", p + i, obj);
                found++;
            }
        }
    }
}


// ---- race against a replay (ESWC, Sunrise, Original); the addresses and the stepping logic are in gamectl_replay.h
//
// playReplayFile copies the replay into GameData\Tracks\Replays\Downloaded\_Horizon\ (unique name), runs the game's own
// replay rescan (what the Replays menu does when it is entered), finds the info whose file is the copy by its file name,
// marks only that info as selected (+0x2c, the flag MenuReplay_OnOk copies), sets ChallengeType 7 as the Replays button
// does and calls MenuReplay_OnOk. The menu result 4 goes to the app loop, which merges the replay and shows
// DialogViewReplay. tick() then waits for the dialog and calls DialogViewReplay_OnPlay, which the Play button does, and
// afterwards logs the race's ghost count (stepGhostWatch, read only).
constexpr size_t kInfoSelected = 0x2c; // CConstructionReplayRecordInfo: the Replays menu's selection flag
constexpr size_t kInfoFolder = 0x18;   // OnOk skips infos with this field set
constexpr size_t kLayerPages = 0x5c;   // dialog layer: page count, items at +0x60
const char kViewerPageName[] = "FrameDialogViewReplay2";

ReplayRun g_replay;
GhostWatch g_ghostWatch;
int g_watchReplayGhosts = -1; // ghosts of the merged replay at the press
void* g_viewerPage = nullptr;
bool g_viewerPageLooked = false;
wchar_t g_replayCopy[MAX_PATH] = {};

const ReplaySpec* replaySpec() { return g_spec ? findReplaySpec(g_spec->game) : nullptr; }

bool replayCodeOk(const ReplaySpec& r, const char** why) {
    uint8_t b[kSigMax] = {};
    if (!bytesAt(A(r.onPlay), b, 11) || !sigMatches(sigOnPlay(r), b, 11)) {
        *why = "DialogViewReplay_OnPlay";
        return false;
    }
    const Sig ok = sigOnOk(r, g_delta);
    if (!bytesAt(A(r.onOk), b, ok.len) || !sigMatches(ok, b, ok.len)) {
        *why = "MenuReplay_OnOk";
        return false;
    }
    const Sig rs = sigRescan(r, g_delta);
    if (!bytesAt(A(r.rescan), b, rs.len) || !sigMatches(rs, b, rs.len)) {
        *why = "the replay rescan";
        return false;
    }
    const Sig tc = sigTypeCheck(r);
    if (r.appChallengeType != g_spec->appChallengeType || !bytesAt(A(r.typeCheck), b, tc.len) || !sigMatches(tc, b, tc.len)) {
        *why = "the play fiber's ChallengeType 7 branch";
        return false;
    }
    return true;
}

// Count of a {count, items} buffer at obj+off; -1 when unreadable.
int bufferCount(const void* obj, size_t off) {
    uint32_t n = 0;
    if (!obj || !readAt(obj, off, &n) || n > 4096) return -1;
    return static_cast<int>(n);
}

// The merged replay the viewer shows (the app field type 7 takes the ghosts from) and its ghost count.
int mergedReplayGhosts(const ReplaySpec& r, void* app, void** replay) {
    *replay = nullptr;
    if (!app || !readAt(app, r.appReplay, replay) || !*replay) return -1;
    return bufferCount(*replay, r.replayGhosts);
}

// The race's RaceGhosts offset: the reflection's when it has one (it agrees with the table in all three exes), else the table's.
size_t raceGhostsOffset(const ReplaySpec& r) {
    static int logged = 0;
    const int off = reflect::offsetOf("CTrackManiaRace1P", "RaceGhosts");
    if (off > 0 && static_cast<size_t>(off) != r.raceGhosts && !logged) {
        logged = 1;
        logf("gamectl: replay: CTrackManiaRace1P.RaceGhosts is at +0x%X (reflection), the table says +0x%X", off, (unsigned)r.raceGhosts);
    }
    return off > 0 ? static_cast<size_t>(off) : r.raceGhosts;
}

bool replayDir(wchar_t* out, size_t cap) {
    wchar_t base[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, base, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return false;
    wchar_t* slash = wcsrchr(base, L'\\');
    if (!slash) return false;
    slash[1] = 0;
    swprintf_s(out, cap, L"%sGameData\\Tracks\\Replays\\Downloaded\\_Horizon\\", base);
    return true;
}

// The replay rescan: a thiscall on the app, the same call the Replays menu makes when it is entered.
bool callRescan(const ReplaySpec& r, void* app) {
    __try {
        reinterpret_cast<void(__thiscall*)(void*)>(A(r.rescan))(app);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("gamectl: replay: exception 0x%08X in the replay rescan", GetExceptionCode());
        return false;
    }
}

// Clears the selection flag of every info and sets it on `pick`; false if an info is unreadable. Returns how many
// infos were selected before (not counting `pick`) in *wasSelected.
bool selectOnly(const std::vector<void*>& infos, void* pick, int* wasSelected) {
    __try {
        *wasSelected = 0;
        for (void* i : infos) {
            int* f = reinterpret_cast<int*>(static_cast<char*>(i) + kInfoSelected);
            if (*f != 0 && i != pick) (*wasSelected)++;
            *f = (i == pick) ? 1 : 0;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("gamectl: replay: exception 0x%08X while setting the selection", GetExceptionCode());
        return false;
    }
}

bool callOnOk(const ReplaySpec& r, void* menus) {
    __try {
        reinterpret_cast<void(__thiscall*)(void*)>(A(r.onOk))(menus);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("gamectl: replay: exception 0x%08X in MenuReplay_OnOk", GetExceptionCode());
        return false;
    }
}

bool callOnPlay(const ReplaySpec& r, void* menus) {
    __try {
        reinterpret_cast<void(__thiscall*)(void*)>(A(r.onPlay))(menus);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("gamectl: replay: exception 0x%08X in DialogViewReplay_OnPlay", GetExceptionCode());
        return false;
    }
}

// The dialog page of the replay viewer, found the way DialogViewReplay finds it: the game's own name -> id function,
// then the layer's page with that id (page vtable +0x10 returns a pointer to the page's id). nullptr when not found.
using IdFn = void*(__cdecl*)(void*, const char*);
using PageIdFn = uint32_t*(__thiscall*)(void*);
void* findViewerPage(const ReplaySpec& r, void* menus) {
    __try {
        void* layer = *reinterpret_cast<void**>(static_cast<char*>(menus) + r.menusDialogLayer);
        if (!layer) return nullptr;
        uint32_t id[4] = {};
        reinterpret_cast<IdFn>(A(r.idFn))(id, kViewerPageName);
        if (id[0] == 0 || id[0] == 0xffffffffu) return nullptr;
        const uint32_t count = *reinterpret_cast<uint32_t*>(static_cast<char*>(layer) + kLayerPages);
        void** items = *reinterpret_cast<void***>(static_cast<char*>(layer) + kLayerPages + 4);
        if (!items || count == 0 || count > 256) return nullptr;
        for (uint32_t i = 0; i < count; i++) {
            void* page = items[i];
            if (!page) continue;
            void** vt = *reinterpret_cast<void***>(page);
            const uint32_t* pid = reinterpret_cast<PageIdFn>(vt[4])(page);
            if (pid && *pid == id[0]) return page;
        }
        return nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("gamectl: replay: exception 0x%08X while looking for the viewer's dialog page", GetExceptionCode());
        return nullptr;
    }
}

struct DialogObs {
    bool ok = false;
    bool layerShown = false;
    int dialogResult = 0;
    void* activePage = nullptr;
    int menuResult = 0;
};
DialogObs readDialog(const ReplaySpec& r, void* menus) {
    DialogObs d;
    void* layer = nullptr;
    int shown = 0;
    if (!readAt(menus, r.menusDialogLayer, &layer) || !readAt(menus, r.menusDialogResult, &d.dialogResult) ||
        !readAt(menus, r.menusActivePage, &d.activePage) || !readAt(menus, g_spec->menusResult, &d.menuResult))
        return d;
    if (layer && !readAt(layer, kLayerShown, &shown)) return d;
    d.layerShown = layer && shown != 0;
    d.ok = true;
    return d;
}

void stepReplay() {
    if (g_replay.phase == ReplayPhase::Idle) return;
    const ReplaySpec* r = replaySpec();
    void* app = appPtr();
    void* menus = (r && app) ? menusPtr(app) : nullptr;
    ReplayObs o;
    o.nowMs = GetTickCount();
    o.inMenu = r && menus && state() == State::MainMenu;
    if (o.inMenu) {
        const DialogObs d = readDialog(*r, menus);
        o.layerShown = d.ok && d.layerShown;
        o.dialogResult = d.ok ? d.dialogResult : -1;
        if (d.ok && !g_viewerPageLooked && d.layerShown) {
            // the layer's pages exist from the menus' start; looked up once the first dialog is up
            g_viewerPage = findViewerPage(*r, menus);
            g_viewerPageLooked = true;
            logf("gamectl: replay: viewer dialog page %s (%p)", g_viewerPage ? "found" : "NOT found, weak detection", g_viewerPage);
        }
        o.pageKnown = g_viewerPage != nullptr;
        o.pageIsViewer = d.ok && g_viewerPage && d.activePage == g_viewerPage;
    }
    const ReplayPhase before = g_replay.phase;
    ReplayWhy why = ReplayWhy::None;
    const int frames = g_replay.frames + 1;
    const DWORD t0 = g_replay.startMs;
    const ReplayAction a = replayStep(g_replay, o, &why);
    switch (a) {
    case ReplayAction::PressPlay: {
        // what the race will be: ChallengeType 7 = the replay's map with its ghosts (gamectl_replay.h)
        int type = -1;
        readAt(app, r->appChallengeType, &type);
        void* merged = nullptr;
        g_watchReplayGhosts = mergedReplayGhosts(*r, app, &merged);
        logf("gamectl: replay: %s after %d frames (%lu ms): pressing Play (press %d); ChallengeType %d, merged replay %p with %d ghost(s)",
             before == ReplayPhase::WaitViewer ? "viewer dialog up" : "dialog still open", frames, o.nowMs - t0, g_replay.presses,
             type, merged, g_watchReplayGhosts);
        if (!callOnPlay(*r, menus)) g_replay = ReplayRun();
        break;
    }
    case ReplayAction::Finished:
        logf("gamectl: replay: done after %d frames (%lu ms): %s", frames, o.nowMs - t0,
             why == ReplayWhy::Started ? "the game left the menus (race loading)" : "the dialog closed");
        ghostWatchStart(g_ghostWatch, o.nowMs);
        break;
    case ReplayAction::GiveUp:
        if (why == ReplayWhy::ViewerTimeout)
            logf("gamectl: replay: gave up after %d frames (%lu ms): the viewer dialog did not come up (menus %s, dialog layer %s, "
                 "dialog result %d, viewer page %s)", frames, o.nowMs - t0, o.inMenu ? "yes" : "no", o.layerShown ? "shown" : "hidden",
                 o.dialogResult, o.pageKnown ? (o.pageIsViewer ? "active" : "not active") : "unknown");
        else
            logf("gamectl: replay: gave up after %d frames (%lu ms): Play was pressed %d times but the dialog stayed open", frames,
                 o.nowMs - t0, kReplayMaxPresses);
        break;
    default: break;
    }
}

// After the press: the race that follows, its ChallengeType and its RaceGhosts (the replay's ghosts in a type 7 race).
// Read only; one line when the race is up, one when the ghosts are there or the watch ends without them.
void stepGhostWatch() {
    if (!g_ghostWatch.active) return;
    const ReplaySpec* r = replaySpec();
    void* app = appPtr();
    void* race = nullptr;
    const bool inRace = r && app && state() == State::SoloRace && (race = racePtr(app)) != nullptr;
    const int ghosts = inRace ? bufferCount(race, raceGhostsOffset(*r)) : -1;
    const DWORD now = GetTickCount();
    const DWORD t0 = g_ghostWatch.startMs;
    const GhostWatchWhy w = ghostWatchStep(g_ghostWatch, now, inRace, ghosts);
    if (w == GhostWatchWhy::None) return;
    int type = -1;
    if (r && app) readAt(app, r->appChallengeType, &type);
    const char* cls = inRace ? reflect::className(reflect::classOfObject(race)) : nullptr;
    switch (w) {
    case GhostWatchWhy::RaceUp:
        logf("gamectl: replay: race up %lu ms after the press: %s %p, ChallengeType %d, RaceGhosts %d (the merged replay had %d)",
             now - t0, cls ? cls : "?", race, type, ghosts, g_watchReplayGhosts);
        break;
    case GhostWatchWhy::Ghosts: {
        void* first = nullptr;
        void** items = nullptr;
        if (readAt(race, raceGhostsOffset(*r) + 4, &items) && items) readAt(items, 0, &first);
        const char* gcls = first ? reflect::className(reflect::classOfObject(first)) : nullptr;
        logf("gamectl: replay: the race has the replay's ghost(s): RaceGhosts %d (first %s %p), ChallengeType %d, %s %p, %lu ms after "
             "the press", ghosts, gcls ? gcls : "?", first, type, cls ? cls : "?", race, now - t0);
        break;
    }
    case GhostWatchWhy::NoGhosts:
        logf("gamectl: replay: NO ghost in the race %lu ms after the press: RaceGhosts %d, ChallengeType %d (7 = race against the "
             "replay), %s %p, the merged replay had %d ghost(s)", now - t0, ghosts, type, cls ? cls : "?", race, g_watchReplayGhosts);
        break;
    case GhostWatchWhy::Left:
        logf("gamectl: replay: the race ended before its ghosts were seen (%lu ms after the press, ChallengeType %d)", now - t0, type);
        break;
    case GhostWatchWhy::NoRace:
        logf("gamectl: replay: no solo race within %lu ms after the press (ChallengeType %d), not watching for the ghost", now - t0,
             type);
        break;
    default: break;
    }
}

// ---- a ghost added to the running solo race (TMNF/TMUF); addresses, checks and decisions in gamectl_ghost.h
//
// Memory written (only without Competition Patch): the global s_CryptedCheckMedalTimes (0 around the load, put back
// after it, as LoadGhostFromIndex does) and whatever the game's own functions write (the race's ghost list through
// its Add, the ghost's car through Ghosts_ResetGhost). No code is changed.

bool ghostReadBytes(uintptr_t addr, uint8_t* out, size_t n, void*) { return bytesAt(addr, out, n); }

// The races ghosts were added to, and how many (a new race object starts at 0 again).
void* g_ghostRace = nullptr;
int g_ghostCount = 0;
wchar_t g_ghostCopy[MAX_PATH] = {};

bool ghostDir(wchar_t* out, size_t cap) {
    wchar_t maps[MAX_PATH];
    if (!tracksDir(maps, MAX_PATH)) return false;
    // ...\Tracks\Challenges\Downloaded\_Horizon\ -> ...\Tracks\Replays\Downloaded\_Horizon\ (same user folder rule)
    wchar_t* at = wcsstr(maps, L"\\Tracks\\Challenges\\");
    if (!at) return false;
    at[0] = 0;
    swprintf_s(out, cap, L"%s\\Tracks\\Replays\\Downloaded\\_Horizon\\", maps);
    return true;
}

struct FastStringInt { // CFastStringInt {u32 length, wchar_t* text}, read only by FindFid
    uint32_t len;
    const wchar_t* text;
};

void* callFindFid(const GhostSpec& s, const wchar_t* path) {
    __try {
        char* engine = *reinterpret_cast<char**>(A(s.global[kMainEngine]));
        if (!engine) return nullptr;
        // CMwEngineMain.Engines {count, items} at +0x20; [0xb] = CSystemEngine (what LaunchManiaCodeAction reads)
        const uint32_t count = *reinterpret_cast<uint32_t*>(engine + 0x20);
        void** items = *reinterpret_cast<void***>(engine + 0x24);
        if (count <= 0xb || !items || !items[0xb]) return nullptr;
        FastStringInt str = {static_cast<uint32_t>(wcslen(path)), path};
        return reinterpret_cast<void*(__thiscall*)(void*, void*, const FastStringInt*, int)>(A(s.fn[kFindFid]))(items[0xb], nullptr,
                                                                                                         &str, 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("gamectl: ghost: exception 0x%08X in FindFid", GetExceptionCode());
        return nullptr;
    }
}

// LoadGhostFromIndex's load: s_Crypted = 0, LoadFromFid(&rec, fid, 7), s_Crypted back, AddRef(rec). Returns rec (one
// reference of ours, release with callRelease) or nullptr.
void* loadRecord(const GhostSpec& s, void* fid) {
    int* crypted = reinterpret_cast<int*>(A(s.global[kCrypted]));
    int old = 1;
    void* rec = nullptr;
    __try {
        old = *crypted;
        *crypted = 0;
        reinterpret_cast<int(__cdecl*)(void**, void*, uint32_t)>(A(s.fn[kLoadFromFid]))(&rec, fid, kArchiveReplay);
        *crypted = old;
        if (rec) reinterpret_cast<uint32_t(__thiscall*)(void*)>(A(s.fn[kAddRef]))(rec);
        return rec;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *crypted = old;
        logf("gamectl: ghost: exception 0x%08X in LoadFromFid", GetExceptionCode());
        return nullptr;
    }
}

void callRelease(const GhostSpec& s, void* nod) {
    __try {
        reinterpret_cast<uint32_t(__thiscall*)(void*)>(A(s.fn[kRelease]))(nod);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("gamectl: ghost: exception 0x%08X in MwRelease", GetExceptionCode());
    }
}

bool isKindOfId(void* nod, uint32_t classId) {
    __try {
        void** vt = *reinterpret_cast<void***>(nod);
        return reinterpret_cast<int(__thiscall*)(void*, uint32_t)>(vt[0x10 / 4])(nod, classId) != 0; // MwIsKindOf
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void* callDuplicate(const GhostSpec& s, void* ghost) {
    void* copy = ghost;
    __try {
        reinterpret_cast<int(__cdecl*)(void**, int)>(A(s.fn[kDuplicate]))(&copy, 0);
        return copy != ghost ? copy : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("gamectl: ghost: exception 0x%08X in Duplicate", GetExceptionCode());
        return nullptr;
    }
}

bool callBufAdd(const GhostSpec& s, void* race, void* ghost) {
    void* ref = ghost; // a CMwNodRef<CGameCtnGhost> is one pointer; Add takes the reference itself
    __try {
        reinterpret_cast<void(__thiscall*)(void*, void* const*)>(A(s.fn[kBufAdd]))(static_cast<char*>(race) + kRaceGhosts, &ref);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("gamectl: ghost: exception 0x%08X in the ghost list's Add", GetExceptionCode());
        return false;
    }
}

void* callLocalInfo(const GhostSpec& s, void* race) {
    __try {
        return reinterpret_cast<void*(__thiscall*)(void*)>(A(s.fn[kLocalInfo]))(race);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("gamectl: ghost: exception 0x%08X in GetLocalPlayerInfo", GetExceptionCode());
        return nullptr;
    }
}

bool callResetGhost(const GhostSpec& s, void* race, void* ghost, uint32_t startTime, uint32_t index) {
    __try {
        reinterpret_cast<void(__thiscall*)(void*, void*, uint32_t, int, uint32_t)>(A(s.fn[kResetGhost]))(race, ghost, startTime, 0, index);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("gamectl: ghost: exception 0x%08X in Ghosts_ResetGhost", GetExceptionCode());
        return false;
    }
}

// Identifier ids {uid, collection} of a challenge.
bool challengeIdent(void* challenge, uint32_t out[2]) {
    return challenge && readAt(challenge, kChallengeIdent, &out[0]) && readAt(challenge, kChallengeIdent + 4, &out[1]);
}

// The race's ghost list holds `ghost`.
bool raceHasGhost(void* race, void* ghost, uint32_t* countOut) {
    uint32_t count = 0;
    void** items = nullptr;
    if (!readAt(race, kRaceGhosts, &count) || !readAt(race, kRaceGhosts + 4, &items) || count > 1024) return false;
    if (countOut) *countOut = count;
    for (uint32_t i = 0; i < count; i++) {
        void* g = nullptr;
        if (readAt(items, i * 4, &g) && g == ghost) return true;
    }
    return false;
}

// The game's opponent list on the left: rebuilt the way ChallengeMainLoop does after the player picked opponents
// (race->vt[0xe8]() -> UpdatePositions), so the added ghost shows there with its nickname and time. Only when the code
// matches (listCodeOk, once per start), the race's vtable slot is the game's GetRaceInterface and the object it gives
// is a CTrackManiaRaceInterface. A failure only leaves the list as it was.
bool refreshOpponentList(void* race) {
    const ListSpec* ls = g_spec ? findListSpec(g_spec->game) : nullptr;
    static int listState = 0; // 0 unchecked, 1 ok, -1 differs
    if (!ls) return false;
    if (listState == 0) {
        char why[64] = {};
        listState = listCodeOk(*ls, g_delta, &ghostReadBytes, nullptr, why, sizeof(why)) ? 1 : -1;
        logf("gamectl: ghost: opponent list code check %s%s", listState > 0 ? "ok" : "FAILED: ", listState > 0 ? "" : why);
    }
    if (listState < 0) return false;
    void** vt = nullptr;
    uintptr_t slot = 0;
    if (!readAt(race, 0, &vt) || !vt || !readAt(vt, kRaceVtRaceInterface, &slot) || !raceInterfaceSlotOk(*ls, g_delta, slot)) {
        logf("gamectl: ghost: opponent list not updated (race vtable slot 0x%x is %p)", static_cast<unsigned>(kRaceVtRaceInterface),
             reinterpret_cast<void*>(slot));
        return false;
    }
    void* iface = nullptr;
    __try {
        iface = reinterpret_cast<void*(__thiscall*)(void*)>(slot)(race);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("gamectl: ghost: exception 0x%08X in GetRaceInterface", GetExceptionCode());
        return false;
    }
    if (!iface || !reflect::isKindOf(reflect::classOfObject(iface), "CTrackManiaRaceInterface")) {
        logf("gamectl: ghost: opponent list not updated (no race interface: %p)", iface);
        return false;
    }
    __try {
        reinterpret_cast<void(__thiscall*)(void*)>(A(ls->fn[kUpdatePositions]))(iface);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("gamectl: ghost: exception 0x%08X in UpdatePositions", GetExceptionCode());
        return false;
    }
    return true;
}

} // namespace

Result addRaceGhost(const wchar_t* path, GhostAdded* out) {
    if (out) *out = GhostAdded();
    const GhostSpec* gs = g_spec ? findGhostSpec(g_spec->game) : nullptr;
    GhostEnv env;
    env.specKnown = gs != nullptr;
    char why[96] = {};
    static int codeState = 0; // 0 unchecked, 1 ok, -1 differs (checked once per start)
    if (gs && codeState == 0) {
        uint32_t hooked = 0;
        codeState = ghostCodeOk(*gs, g_delta, &ghostReadBytes, nullptr, why, sizeof(why), &hooked) ? 1 : -1;
        logf("gamectl: ghost: code check %s%s%s", codeState > 0 ? "ok (15 functions, 13 call/global links)" : "FAILED: ",
             codeState > 0 ? "" : why, codeState > 0 ? "" : " - adding ghosts is off for this exe");
        if (codeState > 0 && hooked)
            logf("gamectl: ghost: another mod hooks the start of functions (mask 0x%x); called through its hook", hooked);
    }
    env.codeOk = codeState > 0;
    env.competitionPatch = GetModuleHandleW(L"TMCompPatch.dll") != nullptr;
    env.state = state();
    void* app = appPtr();
    void* race = app ? racePtr(app) : nullptr;
    env.raceIs1P = race && reflect::isKindOf(reflect::classOfObject(race), "CTrackManiaRace1P");
    if (race != g_ghostRace) {
        g_ghostRace = race;
        g_ghostCount = 0;
    }
    env.addedThisRace = g_ghostCount;
    const Result guard = ghostGuard(env);
    if (guard != Result::Ok) {
        logf("gamectl: ghost: refused (%d): %s", static_cast<int>(guard),
             guard == Result::NotSupported ? "exe not supported"
             : guard == Result::CompPatch  ? "Competition Patch is loaded"
             : env.addedThisRace >= kMaxAddedGhosts ? "8 ghosts added to this race already"
                                                    : "not in a solo race");
        return guard;
    }
    // 1. a copy in the user folder (FindFid resolves a path only under a folder the game knows)
    if (!path || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        logf("gamectl: ghost: file not found");
        return Result::FileError;
    }
    wchar_t dir[MAX_PATH], dst[MAX_PATH];
    if (!ghostDir(dir, MAX_PATH) || !makeDirs(dir)) {
        logf("gamectl: ghost: cannot create the replays folder");
        return Result::FileError;
    }
    swprintf_s(dst, L"%sHZ_%010lu.Replay.Gbx", dir, GetTickCount());
    if (!CopyFileW(path, dst, FALSE)) {
        logf("gamectl: ghost: copy failed (%lu)", GetLastError());
        return Result::FileError;
    }
    wcscpy_s(g_ghostCopy, dst);
    logf("gamectl: ghost: race %p (%u added before), copy %ls", race, static_cast<unsigned>(g_ghostCount), dst);
    // 2. the game's loader, as LoadGhostFromIndex
    void* fid = callFindFid(*gs, dst);
    if (!fid) {
        logf("gamectl: ghost: FindFid found no file for the copy (folder not known to the game?)");
        return Result::FileError;
    }
    void* rec = loadRecord(*gs, fid);
    if (!rec) {
        logf("gamectl: ghost: LoadFromFid gave nothing (fid %p)", fid);
        return Result::FileError;
    }
    Result res = Result::Ok;
    void* copy = nullptr;
    int32_t time = -1;
    int pick = -1;
    do {
        if (!isKindOfId(rec, kReplayRecordClass)) {
            logf("gamectl: ghost: the file is not a replay record");
            res = Result::FileError;
            break;
        }
        // 3. the map: the game's own identifier compare (SetDirectOpponentGhosts)
        void* recMap = nullptr;
        void* raceMap = nullptr;
        uint32_t a[2] = {}, b[2] = {};
        readAt(rec, kRecordChallenge, &recMap);
        readAt(race, kRaceChallenge, &raceMap);
        const bool haveRace = challengeIdent(raceMap, a), haveRec = challengeIdent(recMap, b);
        if (!sameMapIdent(haveRace, a, haveRec, b)) {
            logf("gamectl: ghost: another map (race ident %08X/%08X%s, replay ident %08X/%08X%s)", a[0], a[1], haveRace ? "" : " unread",
                 b[0], b[1], haveRec ? "" : recMap ? " unread" : " - no map in the replay");
            res = Result::WrongMap;
            break;
        }
        // 4. the best finished ghost of the record
        uint32_t count = 0;
        void** items = nullptr;
        if (!readAt(rec, kRecordGhosts, &count) || !readAt(rec, kRecordGhosts + 4, &items) || count == 0 || count > 64) {
            logf("gamectl: ghost: the replay has %u ghosts", count);
            res = Result::FileError;
            break;
        }
        int32_t times[64];
        for (uint32_t i = 0; i < count; i++) {
            void* g = nullptr;
            times[i] = -1;
            if (readAt(items, i * 4, &g) && g) readAt(g, kGhostRaceTime, &times[i]);
        }
        pick = pickGhost(times, static_cast<int>(count));
        if (pick < 0) {
            logf("gamectl: ghost: none of the %u ghosts has a finish time", count);
            res = Result::FileError;
            break;
        }
        time = times[pick];
        void* ghost = nullptr;
        if (!readAt(items, static_cast<size_t>(pick) * 4, &ghost) || !ghost) {
            res = Result::GameError;
            break;
        }
        // 5. a copy of its own (LoadGhostFromIndex does the same), so the record can go
        copy = callDuplicate(*gs, ghost);
        if (!copy) {
            logf("gamectl: ghost: Duplicate gave nothing");
            res = Result::GameError;
            break;
        }
        logf("gamectl: ghost: record %p, %u ghost(s), picked #%d (%d ms), copy %p", rec, count, pick, time, copy);
    } while (false);
    callRelease(*gs, rec); // our reference from loadRecord
    if (res != Result::Ok) return res;
    // 6. into the race's ghost list (the game's Add takes the reference); Ghosts_Restart starts it from now on
    uint32_t before = 0;
    raceHasGhost(race, nullptr, &before);
    if (!callBufAdd(*gs, race, copy)) return Result::GameError;
    uint32_t after = 0;
    const bool inList = raceHasGhost(race, copy, &after);
    logf("gamectl: ghost: race ghost list %u -> %u%s", before, after, inList ? "" : " - the copy is NOT in it");
    if (!inList) return Result::GameError;
    g_ghostCount++;
    // 7. live: the run's start time, as ResetPlayer passes it to Ghosts_Restart
    void* info = callLocalInfo(*gs, race);
    uint32_t raceState = 0xffffffffu, startTime = 0;
    const bool haveInfo = info && readAt(info, kInfoRaceState, &raceState) && readAt(info, kInfoStartTime, &startTime);
    bool live = false;
    if (startLive(haveInfo, raceState, startTime)) {
        live = callResetGhost(*gs, race, copy, startTime, after - 1);
        void* car = nullptr;
        readAt(copy, kGhostCar, &car);
        logf("gamectl: ghost: started now (RaceState %u, start time %u): %s, car %p", raceState, startTime, live ? "ok" : "failed", car);
    } else {
        logf("gamectl: ghost: starts with the next restart (player info %p, RaceState %u, start time %u)", info, raceState, startTime);
    }
    // 8. the game's opponent list on the left names it (as after the player picked opponents)
    const bool listed = refreshOpponentList(race);
    logf("gamectl: ghost: opponent list %s", listed ? "updated" : "left as it was");
    if (out) {
        out->live = live;
        out->raceTime = time;
        out->index = static_cast<int>(after) - 1;
        out->listed = listed;
    }
    return Result::Ok;
}

Game init(LogFn log, bool allowExperimentalOriginal) {
    g_log = log;
    g_experimental = allowExperimentalOriginal;
    auto* base = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const uint32_t ts = nt->FileHeader.TimeDateStamp;
    g_spec = nullptr;
    g_delta = reinterpret_cast<uintptr_t>(base) - 0x400000;
    for (const Spec& s : kSpecs)
        if (s.timestamp == ts) g_spec = &s;
    const bool reflection = reflect::init(ts);
    if (g_spec) {
        g_game = g_spec->game;
        logf("gamectl: %s (PE timestamp %08X, image base %p%s), reflection %s", g_spec->name, ts, base,
             g_delta ? ", relocated: link addresses moved" : "", reflection ? "ok" : "missing");
        return g_game;
    }
    g_game = Game::Unknown;
    logf("gamectl: unknown exe (PE timestamp %08X), reflection %s - play/quit disabled%s", ts,
         reflection ? "found by pattern" : "missing", allowExperimentalOriginal ? ", running discovery" : "");
    if (allowExperimentalOriginal) {
        discover();
        // An unknown exe with the TrackMania app class (e.g. another TM Original build): reported, never controlled.
        if (reflect::findClass("CTrackMania")) g_game = Game::Original;
    }
    return g_game;
}

Game game() { return g_game; }

void* appObject() { return appPtr(); }

const char* gameName() {
    if (g_spec) return g_spec->name;
    return g_game == Game::Original ? "TrackMania Original (experimental, not supported yet)" : "unknown";
}

State state() {
    void* app = appPtr();
    if (!app) return State::Loading;
    if (void* race = racePtr(app)) {
        const reflect::ClassInfo* c = reflect::classOfObject(race);
        const char* name = reflect::className(c);
        if (reflect::isKindOf(c, "CTrackManiaRace1P")) return State::SoloRace;
        if (name && strstr(name, "Net")) return State::NetRace;
        if (name && strstr(name, "Editor")) return State::Editor;
        return State::Unknown;
    }
    int editorOff = reflect::offsetOf("CTrackMania", "Editor");
    void* editor = nullptr;
    if (editorOff >= 0 && readAt(app, editorOff, &editor) && editor) return State::Editor;
    return menusPtr(app) ? State::MainMenu : State::Loading;
}

bool isOnline() { return state() == State::NetRace; }

Result playMapFile(const wchar_t* path) {
    if (!g_spec) return Result::NotSupported;
    if (state() != State::MainMenu) return Result::WrongState;
    void* app = appPtr();
    void* menus = app ? menusPtr(app) : nullptr;
    if (!menus) return Result::WrongState;
    // A result the menu fiber has not handed on yet (a button pressed this frame): not ours to overwrite.
    int pending = 0;
    if (!readAt(menus, g_spec->menusResult, &pending)) return Result::GameError;
    if (pending != 0) {
        logf("gamectl: the menu is busy (result %d pending), not starting a map", pending);
        return Result::WrongState;
    }
    // The selected-info field must be where the reflection says (the game reads it to load the map).
    const int selOff = reflect::offsetOf("CTrackManiaMenus", "SelectedChallengeInfo");
    if (selOff >= 0 && static_cast<size_t>(selOff) != g_spec->menusSelected) {
        logf("gamectl: CTrackManiaMenus.SelectedChallengeInfo is at +0x%X, expected +0x%X - not starting a map", selOff,
             (unsigned)g_spec->menusSelected);
        return Result::GameError;
    }
    wchar_t dir[MAX_PATH], dst[MAX_PATH];
    if (!tracksDir(dir, MAX_PATH) || !makeDirs(dir)) {
        logf("gamectl: cannot create the tracks folder");
        return Result::FileError;
    }
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        logf("gamectl: map file not found (%lu)", GetLastError());
        return Result::FileError;
    }
    // The source may be anywhere (a plugin's data folder, a download folder): it is copied into the one folder
    // the game scans under a unique name and found again by that file name (gamectl_pick.h says why pointers and
    // counts are no proof).
    char src8[MAX_PATH * 3] = {};
    WideCharToMultiByte(CP_UTF8, 0, path, -1, src8, sizeof(src8), nullptr, nullptr);
    const lr::GbxMapHeader hdr = lr::readChallengeHeaderFile(src8);
    if (!hdr.ok) {
        logf("gamectl: not a readable challenge file (%s)", hdr.error.c_str());
        return Result::FileError;
    }
    std::vector<void*> before, after;
    if (!snapshotInfos(before, A(g_spec->infos))) return Result::GameError;
    swprintf_s(dst, L"%sHZ_%010lu.Challenge.Gbx", dir, GetTickCount());
    if (!CopyFileW(path, dst, FALSE)) {
        logf("gamectl: copy failed (%lu)", GetLastError());
        return Result::FileError;
    }
    const DWORD t0 = GetTickCount();
    if (!refreshInfos(app) || !snapshotInfos(after, A(g_spec->infos))) return Result::GameError;
    const int goff = goldOffset();
    const int nameOff = fidFileNameOffset();
    const wchar_t* slash = wcsrchr(dst, L'\\');
    char want[MAX_PATH] = {};
    WideCharToMultiByte(CP_ACP, 0, slash ? slash + 1 : dst, -1, want, sizeof(want), nullptr, nullptr);
    PickReport rep;
    const int pick = pickCopiedChallenge(
        before, after, [nameOff](void* info, char* buf, size_t cap) { return infoFileName(info, nameOff, buf, cap); }, want,
        [goff](void* info, int* ms) { return goff >= 0 && readAt(info, static_cast<size_t>(goff), ms); }, hdr.goldMs, &rep);
    logf("gamectl: challenge infos %u -> %u (%d new pointers, rescan %lu ms); %s %s: %d of %u infos have a readable file "
         "name (FileName +0x%X), %d match",
         static_cast<unsigned>(before.size()), static_cast<unsigned>(after.size()), rep.newCount, GetTickCount() - t0,
         rep.method == PickMethod::FileName ? "looking for the file" : "no file names readable, falling back to the gold time of",
         rep.method == PickMethod::FileName ? want : "the new infos", rep.named, static_cast<unsigned>(after.size()), nameOff,
         rep.matches);
    if (pick < 0) {
        if (rep.method == PickMethod::FileName) {
            logf("gamectl: %s", pick == kPickNoNew ? "the game did not list the copy (no info has its file name)"
                                                   : "several infos have the copy's file name, not guessing");
            // what the names look like (the last three infos of the list), for the next look at a failure
            for (size_t i = after.size() > 3 ? after.size() - 3 : 0; i < after.size(); i++) {
                char nm[300] = {};
                if (infoFileName(after[i], nameOff, nm, sizeof(nm))) logf("gamectl: info #%u file name \"%s\"", static_cast<unsigned>(i), nm);
            }
        }
        else
            logf("gamectl: gold %d (offset %d): %s", hdr.goldMs, goff,
                 pick == kPickNoNew ? "the rescan added no info" : "none or several of the new infos match");
        DeleteFileW(dst);
        return Result::NotFound;
    }
    void* info = after[static_cast<size_t>(pick)];
    int kind = -1, gold = -1;
    readAt(info, static_cast<size_t>(infoKindOffset()), &kind);
    if (goff >= 0) readAt(info, static_cast<size_t>(goff), &gold);
    logf("gamectl: picked info %p (#%d, %s, kind %d, gold %d, file header gold %d)%s", info, pick,
         rep.method == PickMethod::FileName ? "by file name" : "by gold time", kind, gold, hdr.goldMs,
         (hdr.goldMs > 0 && gold != hdr.goldMs) ? " - gold differs from the file header" : "");
    if (!setMenuToPlay(app, menus, info)) return Result::GameError;
    logf("gamectl: menu set to play: SelectedChallengeInfo +0x%X, ChallengeType 3, mode +0x%X = %d, result +0x%X = %d",
         (unsigned)g_spec->menusSelected, (unsigned)g_spec->menusMode, g_spec->modeValue, (unsigned)g_spec->menusResult,
         g_spec->resultValue);
    wcscpy_s(g_lastPath, dst);
    logf("gamectl: playing %ls", dst);
    return Result::Ok;
}

Result playReplayFile(const wchar_t* path) {
    if (!g_spec) return Result::NotSupported;
    const ReplaySpec* r = replaySpec();
    if (!r) return Result::NotSupported; // TMNF/TMUF: the host hands the file to the game itself
    if (state() != State::MainMenu) return Result::WrongState;
    if (g_replay.phase != ReplayPhase::Idle) {
        logf("gamectl: replay: the previous replay is still being started");
        return Result::WrongState;
    }
    void* app = appPtr();
    void* menus = app ? menusPtr(app) : nullptr;
    if (!menus) return Result::WrongState;
    const char* why = "";
    if (!replayCodeOk(*r, &why)) {
        logf("gamectl: replay: %s has unexpected bytes - not starting the replay", why);
        return Result::NotSupported;
    }
    const DialogObs d = readDialog(*r, menus);
    if (!d.ok) return Result::GameError;
    // Leaving a race through its quit dialog (ours or the player's Esc > Quit) leaves the Quit button's dialog result
    // in the menus (TMO 2026-11-26: "dialog result 14" with the dialog hidden, for good): the app has handled it once
    // the main menu is there. Not "busy" then; the main menu must have settled for a moment, and the stale result is
    // cleared so the viewer dialog's own answer is seen.
    const uint32_t quitValue = quitDialogValue();
    const bool staleQuit = !d.layerShown && d.menuResult == 0 && d.dialogResult != 0 && quitValue != 0 &&
                           static_cast<uint32_t>(d.dialogResult) == quitValue;
    if (staleQuit) {
        const DWORD settled = menuSettledMs();
        if (settled < kMenuSettleMs) {
            logf("gamectl: replay: the main menu is %lu ms old (after leaving a race), starting the replay a moment later", settled);
            return Result::WrongState;
        }
        if (!writeAt(menus, r->menusDialogResult, 0)) return Result::GameError;
        logf("gamectl: replay: cleared the quit dialog's old result %d (dialog hidden, main menu for %lu ms)", d.dialogResult, settled);
    } else if (d.menuResult != 0 || d.layerShown || d.dialogResult != 0) {
        logf("gamectl: replay: the menu is busy (menu result %d, dialog %s, dialog result %d), not starting a replay", d.menuResult,
             d.layerShown ? "shown" : "hidden", d.dialogResult);
        return Result::WrongState;
    }
    // the menus' selected-infos buffer must be where OnOk writes it (the signature checked the offset in the code)
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        logf("gamectl: replay: file not found (%lu)", GetLastError());
        return Result::FileError;
    }
    uint8_t head[13] = {};
    {
        HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        DWORD got = 0;
        const bool ok = h != INVALID_HANDLE_VALUE && ReadFile(h, head, sizeof(head), &got, nullptr) && got == sizeof(head);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        if (!ok || !isReplayGbxHead(head, sizeof(head))) {
            logf("gamectl: replay: not a replay file of this game (GBX class %02X%02X%02X%02X)", head[12], head[11], head[10], head[9]);
            return Result::FileError;
        }
    }
    wchar_t dir[MAX_PATH], dst[MAX_PATH];
    if (!replayDir(dir, MAX_PATH) || !makeDirs(dir)) {
        logf("gamectl: replay: cannot create the replays folder");
        return Result::FileError;
    }
    swprintf_s(dst, L"%sHZ_%010lu.Replay.Gbx", dir, GetTickCount());
    if (!CopyFileW(path, dst, FALSE)) {
        logf("gamectl: replay: copy failed (%lu)", GetLastError());
        return Result::FileError;
    }
    const DWORD t0 = GetTickCount();
    if (!callRescan(*r, app)) return Result::GameError;
    std::vector<void*> infos;
    if (!snapshotInfos(infos, A(r->infos))) return Result::GameError;
    const int nameOff = fidFileNameOffset();
    const wchar_t* slash = wcsrchr(dst, L'\\');
    char want[MAX_PATH] = {};
    WideCharToMultiByte(CP_ACP, 0, slash ? slash + 1 : dst, -1, want, sizeof(want), nullptr, nullptr);
    void* pick = nullptr;
    int named = 0, matches = 0;
    for (void* info : infos) {
        char nm[MAX_PATH] = {};
        if (!infoFileName(info, nameOff, nm, sizeof(nm))) continue;
        named++;
        if (_stricmp(nm, want) == 0) {
            matches++;
            pick = info;
        }
    }
    logf("gamectl: replay: infos after the rescan (%lu ms): %u, %d with a readable file name (FileName +0x%X), %d match %s",
         GetTickCount() - t0, static_cast<unsigned>(infos.size()), named, nameOff, matches, want);
    if (matches != 1) {
        logf("gamectl: replay: %s", matches == 0 ? "the game did not list the copy (header not readable as a replay of this game?)"
                                                  : "several infos have the copy's file name, not guessing");
        DeleteFileW(dst);
        return Result::NotFound;
    }
    int folder = -1;
    readAt(pick, kInfoFolder, &folder);
    if (folder != 0) {
        logf("gamectl: replay: info %p has +0x%X = %d (OnOk skips it), not starting", pick, (unsigned)kInfoFolder, folder);
        DeleteFileW(dst);
        return Result::GameError;
    }
    ensureCollection(menus); // Sunrise/Original: the race start reads the selected environment collection (see above)
    // The race against the replay runs in the app's ChallengeType, read by the play fiber after Play: 7 races the replay's
    // map with the replay's ghosts, any other type loads the map of menus.SelectedChallengeInfo and races it without them
    // (gamectl_replay.h, top). The main menu's Replays button sets 7 (MenuReplayEditor); gamectl skips that button, so it
    // sets 7 itself. Until 2026-12-01 it set 3 (solo), which gave the race without the ghost (my test 2026-12-01, ESWC),
    // and before that it kept the type of the race left before (TMO 2026-11-27, left from the campaign: RaceA1 with my own
    // ghost, then a crash at that race's end, 0x819946).
    int oldType = -1;
    if (!readAt(app, r->appChallengeType, &oldType)) return Result::GameError;
    if (oldType != kReplayChallengeType && !writeAt(app, r->appChallengeType, kReplayChallengeType)) return Result::GameError;
    int wasSelected = 0;
    bool okCalled = selectOnly(infos, pick, &wasSelected) && callOnOk(*r, menus);
    int result = 0;
    uint32_t selected = 0xffffffffu;
    if (okCalled) {
        readAt(menus, g_spec->menusResult, &result);
        readAt(menus, r->menusSelBuf, &selected);
        logf("gamectl: replay: picked info %p (%u infos, %d others were selected and cleared); MenuReplay_OnOk: menu result %d, "
             "selected buffer %u; ChallengeType %d -> %d (race against the replay, as the Replays button sets it)",
             pick, static_cast<unsigned>(infos.size()), wasSelected, result, selected, oldType, kReplayChallengeType);
    }
    if (!okCalled || result != 4 || selected != 1) {
        if (okCalled) logf("gamectl: replay: OnOk did not select exactly our replay (result %d, selected %u)", result, selected);
        // no viewer and no race come: the menus keep the type they had (with result 4 the viewer still comes, Play there
        // must race the replay)
        if ((!okCalled || result != 4) && oldType != kReplayChallengeType) writeAt(app, r->appChallengeType, oldType);
        return Result::GameError;
    }
    wcscpy_s(g_replayCopy, dst);
    g_viewerPage = nullptr;
    g_viewerPageLooked = false;
    replayStart(g_replay, GetTickCount());
    g_ghostWatch = GhostWatch();
    g_watchReplayGhosts = -1;
    logf("gamectl: replay: waiting for the viewer dialog: %ls", dst);
    return Result::Ok;
}

Result returnToMenu() {
    if (!g_spec) return Result::NotSupported;
    if (state() != State::SoloRace) return Result::WrongState;
    void* app = appPtr();
    void* race = app ? racePtr(app) : nullptr;
    if (!race) return Result::WrongState;
    const QuitSpec* q = quitSpec();
    // TMNF/TMUF: never ButtonQuitOnClick (race status 2): the game opens the puzzle editor the solo race runs under
    // (my test 2026-11-24, A01-Race, the player saw an editor), and with TMUnlimiter the game then crashed in
    // TMUnlimiter.dll+0x1eea5 (LogCrash_7156EEA5.txt, CTrackManiaEditorPuzzle + UIConstruction2Nations on the stack).
    // Esc > Quit (status 0xf, kQuitSpecs) since 2026-11-26.
    if (!q) return Result::NotSupported;
    if (g_leave.active && g_leave.race == race && GetTickCount() - g_leave.start < kLeaveTimeoutMs) return Result::Ok;
    const char* why = "";
    if (!quitCodeOk(*q, &why)) {
        logf("gamectl: %s has unexpected bytes - not leaving the race", why);
        return Result::GameError;
    }
    uint32_t result = 0;
    if (!readAt(race, q->raceResult, &result)) return Result::GameError;
    if (q->forever) {
        // Only where the game's own Esc sets 0xf and the app answers with the quit dialog (ChallengeType 1 or 3; a
        // map from a file / the track browser is 3). A pending status is the game's own (finish, restart): not
        // overwritten, the caller tries again a moment later.
        int type = 0;
        if (!readAt(app, g_spec->appChallengeType, &type)) return Result::GameError;
        if (type != 1 && type != 3) {
            logf("gamectl: ChallengeType %d: Esc would not open the quit dialog here - not leaving the race", type);
            return Result::NotSupported;
        }
        if (result != 0) return Result::WrongState;
    }
    if (result == 0) {
        if (!writeRaceResult(*q, race, q->escResult)) return Result::GameError;
        logf("gamectl: leaving the race like Esc > Quit: race result 0x%X, then the quit dialog's Quit", q->escResult);
    } else {
        logf("gamectl: leaving the race: race result %u already pending, pressing the dialog's Quit when it is up", result);
    }
    g_leave = Leaving();
    g_leave.active = true;
    g_leave.race = race;
    g_leave.start = GetTickCount();
    return Result::Ok;
}

void tick() {
    if (g_spec) {
        const bool menu = state() == State::MainMenu;
        if (menu && !g_inMenu) g_menuSince = GetTickCount();
        g_inMenu = menu;
    }
    stepReplay();
    stepGhostWatch();
    if (!g_leave.active || !g_spec) return;
    const QuitSpec* q = quitSpec();
    void* app = appPtr();
    void* race = app ? racePtr(app) : nullptr;
    g_leave.frames++;
    if (!q || race != g_leave.race) {
        logf("gamectl: race left after %d frames (%lu ms, %d dialog press(es))", g_leave.frames, GetTickCount() - g_leave.start,
             g_leave.presses);
        g_leave = Leaving();
        return;
    }
    if (GetTickCount() - g_leave.start > kLeaveTimeoutMs) {
        logf("gamectl: the race did not end within %lu ms (%d dialog press(es)); leave it by hand", kLeaveTimeoutMs, g_leave.presses);
        g_leave = Leaving();
        return;
    }
    // The app reads the result on its next frame and opens the dialog; at most three presses, 15 frames apart.
    if (g_leave.frames < 2 || g_leave.presses >= 3 || g_leave.frames - g_leave.lastPress < 15) return;
    void* menus = menusPtr(app);
    void* layer = nullptr;
    int shown = 0, dialogResult = -1;
    uint32_t result = 0;
    if (!menus || !readAt(menus, q->menusDialogLayer, &layer) || !layer || !readAt(layer, q->layerShown, &shown) ||
        !readAt(menus, q->menusDialogResult, &dialogResult) || !readAt(race, q->raceResult, &result))
        return;
    // Forever: the main loop may have taken the status already when the dialog is up (not checked statically)
    if (!shown || dialogResult != 0 || (result == 0 && !q->forever)) return;
    g_leave.presses++;
    g_leave.lastPress = g_leave.frames;
    logf("gamectl: quit dialog up after %d frames: pressing its Quit", g_leave.frames);
    if (!pressDialogQuit(*q, menus)) g_leave = Leaving();
}

bool currentMap(MapInfo* out) {
    if (!out || !g_lastPath[0]) return false;
    char utf8[MAX_PATH * 3];
    if (!WideCharToMultiByte(CP_UTF8, 0, g_lastPath, -1, utf8, sizeof(utf8), nullptr, nullptr)) return false;
    lr::GbxMapHeader h = lr::readChallengeHeaderFile(utf8);
    if (!h.ok) return false;
    memset(out, 0, sizeof(*out));
    strncpy_s(out->uid, h.uid.c_str(), _TRUNCATE);
    strncpy_s(out->name, h.name.c_str(), _TRUNCATE);
    strncpy_s(out->author, h.author.c_str(), _TRUNCATE);
    out->authorTime = h.authorMs > 0 ? h.authorMs : -1;
    out->goldTime = h.goldMs > 0 ? h.goldMs : -1;
    out->silverTime = h.silverMs > 0 ? h.silverMs : -1;
    out->bronzeTime = h.bronzeMs > 0 ? h.bronzeMs : -1;
    wcscpy_s(out->path, g_lastPath);
    return true;
}

// Removes the HZ_* copies in `dir` matching `suffix` (names carry a zero-padded tick count, so alphabetical order is
// age order), keeping the newest `keep` and the file `inUse`. Returns how many were removed.
int removeOldCopies(const wchar_t* dir, const wchar_t* suffix, int keep, const wchar_t* inUse) {
    wchar_t pat[MAX_PATH];
    swprintf_s(pat, L"%sHZ_*%s", dir, suffix);
    wchar_t names[256][64];
    int n = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (n < 256 && wcslen(fd.cFileName) < 64) wcscpy_s(names[n++], fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    qsort(names, n, sizeof(names[0]), [](const void* a, const void* b) {
        return wcscmp(static_cast<const wchar_t*>(a), static_cast<const wchar_t*>(b));
    });
    int removed = 0;
    for (int i = 0; i < n - keep; i++) {
        wchar_t full[MAX_PATH];
        swprintf_s(full, L"%s%s", dir, names[i]);
        if (_wcsicmp(full, inUse) != 0 && DeleteFileW(full)) removed++;
    }
    return removed;
}

void cleanupCopies(int keep) {
    wchar_t dir[MAX_PATH];
    if (tracksDir(dir, MAX_PATH)) {
        const int removed = removeOldCopies(dir, L".Challenge.Gbx", keep, g_lastPath);
        if (removed > 0) logf("gamectl: removed %d old map copies from %ls", removed, dir);
    }
    // the replay copies of playReplayFile (ESWC, Sunrise, Original)
    if (replaySpec() && replayDir(dir, MAX_PATH)) {
        const int removed = removeOldCopies(dir, L".Replay.Gbx", keep, g_replayCopy);
        if (removed > 0) logf("gamectl: removed %d old replay copies from %ls", removed, dir);
    }
    // the copies of addRaceGhost (TMNF/TMUF; the race holds its own copy of the ghost, the file is not needed after the load)
    if (g_spec && findGhostSpec(g_spec->game) && ghostDir(dir, MAX_PATH)) {
        const int removed = removeOldCopies(dir, L".Replay.Gbx", keep, g_ghostCopy);
        if (removed > 0) logf("gamectl: removed %d old ghost copies from %ls", removed, dir);
    }
}

} // namespace gamectl

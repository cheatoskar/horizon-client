// Search in the game's own track and replay lists for TMNF/TMUF (host setting BrowserSearch, on by default).
//
// What the game has (TMNF 2.11.26 = TMLoader 2.12.0 code, TmForever.map names; TMUF 2.11.26 the same code at other
// addresses; static analysis 2026-12-17, browsersearch_sites.h):
// - Both lists are the game's file browser: every info of CGameCtnChallengeInfo::s_ChallengeInfos (maps) or
//   CGameCtnReplayRecordInfo::s_ReplayRecordInfos (replays) goes through CGameFid::FilterGameFidsForDisplay, which
//   keeps the entries of the current folder (or all of them when the list is flat), keeps a folder only when something
//   in it is kept, sorts by name and asks a filter function of the menus object for every FILE entry (folders never).
//   The list on screen, its pages, the selection, Ok, Shoot video and so on all work on that result.
// - Replays (Replays in the main menu and Editors > Edit a replay, both CGameCtnMenus::MenuReplay, frame
//   FrameViewReplay2): MenuReplay_FilterAndRedraw builds the list with the filter ReplayRecordInfosFilter, which only
//   hides infos whose +0x54 is set. There is no search.
// - Maps (the track browser of Play, Editors > Edit a track, server playlists: MenuChooseChallenge, frame
//   FramePlayChallenge2): the filter MenuChooseChallenge_GameFidFilter (a virtual, called through a jump in
//   CTrackManiaMenus' method table). The game HAS a search here that hardly anyone knows: '/' in the track browser
//   (CGameCtnApp::ProcessMenuInput -> MenuChooseChallenge_AskStringFilter) opens the game's own dialog "Search filter:";
//   the text lands in menus+0x194 (MenuChooseChallenge_FilterString) and the filter keeps a map when the text is in
//   its name (format codes stripped, ASCII case ignored) or in its author's login, as one piece.
//
// What this does (only without Competition Patch, only on an exe whose code matches the table byte for byte):
// - Replays: '/' in the replay list opens the same game dialog ("Search filter:", CGameDialogs::AskString, bound to
//   the dialogs' own String as the game does when no target is given), with the last search as its text. Ok: the
//   list is built again (MenuReplay_FilterAndRedraw) with the search applied in a hook on ReplayRecordInfosFilter.
//   The hook does what the game's function does (+0x54 == 0) and then the search.
// - Maps: '/' stays the game's own. A hook on the jump to MenuChooseChallenge_GameFidFilter matches the game's own
//   filter text the host's way: the game's function runs with the text's length set to 0 for that one call (put back
//   right after it, in a __finally), then the host's matching decides (every word, accents and case ignored, also
//   the file name and the environment).
// - Matching (browsersearch_core.h): words ANDed, format codes and accents ignored; maps: name, file, author,
//   environment; replays: name, file, player nickname and login, the map's name (by uid from the track list) and
//   author, the time ("0:45.12").
// - The search stays for the whole start, like the game's own track filter. '/' and Ok with an empty field shows
//   everything again. Switching the setting off (or Competition Patch showing up) puts the original bytes back.
//
// Writes to game memory: two jumps (5 bytes each: ReplayRecordInfosFilter's first bytes, the CTrackManiaMenus jump's
// target), put back when it is switched off or Competition Patch shows up; the game's track filter length, 0 for the
// duration of one call of the game's filter and restored right after. Game functions called: AskString (the replay
// dialog), MenuReplay_FilterAndRedraw and, when the game did not take '/' on the track list, the function '/' calls
// there (MenuChooseChallenge_AskStringFilter); on the game thread from the frame, only on the main menu's list without
// a dialog in front, offline, not in a race, an editor or a replay. Nothing touches a race, the network, physics, input or timing.
#include "host/host.h"

#include <cstdio>
#include <string>

#include "common/util.h"
#include "gamectl/gamectl.h"
#include "host/game/browsersearch_core.h"
#include "host/game/browsersearch_sites.h"
#include "host/toasts.h"

namespace horizon {
namespace {

using namespace bsearch;

using FilterFn = int(__thiscall*)(void* menus, void* fid);
using RedrawFn = void(__thiscall*)(void* menus);
using AskFilterFn = int(__thiscall*)(void* menus);
// CGameDialogs::AskString(prompt, nod, param, okNod, okMethod, cancelNod, cancelMethod, showCancel, startText, maxLength,
// password, flags); a null nod binds the entry to the dialogs' own String, null ok/cancel to AskYesNo_Yes/_No.
using AskStringFn = void(__thiscall*)(void* dialogs, const void* prompt, void* nod, const char* param, void* okNod, const char* okMethod,
                                      void* cancelNod, const char* cancelMethod, int showCancel, const void* startText, uint32_t maxLength,
                                      int password, int flags);

struct FastStringInt { // the game's CFastStringInt layout: length, then the text
    uint32_t len;
    const wchar_t* text;
};

// ------------------------------------------------------------------ guarded memory access

bool rd32(uintptr_t addr, uint32_t* out) {
    if (addr < 0x10000) return false;
    __try {
        *out = *reinterpret_cast<const uint32_t*>(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool copyBytes(void* dst, uintptr_t src, size_t n) {
    if (src < 0x10000) return false;
    __try {
        memcpy(dst, reinterpret_cast<const void*>(src), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

class GameMem final : public Mem {
public:
    bool read32(uintptr_t addr, uint32_t* out) override { return rd32(addr, out); }
    bool readBytes(uintptr_t addr, size_t n, void* out) override { return copyBytes(out, addr, n); }
};
GameMem g_mem;

// ------------------------------------------------------------------ state (game thread)

const Build* g_build = nullptr;
uintptr_t g_delta = 0;
volatile LONG g_active = 0; // hooks in and wanted; 0: every detour does what the game's code does
bool g_started = false, g_want = false, g_installed = false, g_gaveUp = false;
DWORD g_lastCpCheck = 0;
std::string g_status = "off";

FilterFn g_origChallenge = nullptr;
RedrawFn g_redraw = nullptr;
AskFilterFn g_askFilter = nullptr;
AskStringFn g_ask = nullptr;
uintptr_t g_prompt = 0;    // the game's L"Search filter:"
uintptr_t g_nameTable = 0; // &CMwId::s_NameTable
uintptr_t g_infos = 0;     // &s_ChallengeInfos

Query g_replayQuery;
// the game's own track filter text, parsed once per change
uint32_t g_mapTextLen = 0, g_mapTextPtr = 0;
std::string g_mapText;
Query g_mapQuery;
// map names for the replays, from the track list (rebuilt at most every 2 s while a list is filtered)
MapNames g_mapNames;
DWORD g_mapNamesAt = 0;
uint32_t g_mapNamesCount = 0xffffffffu;

volatile LONG g_slash = 0; // '/' pressed (window procedure), handled in the frame
int g_mapSlashWait = 0;    // frames left for the game to open its own track search after '/' 
bool g_dialogOpen = false; // our replay dialog is up
uintptr_t g_dialogs = 0, g_menus = 0;
Kind g_lastKind = Kind::None;
std::string g_lastFrame = "?";
bool g_tipShown = false;
volatile LONG g_matchErrors = 0;

struct Patch {
    SiteId site;
    void* detour;
    uint8_t saved[kHookLen];
    bool in;
};
int __fastcall detReplayFilter(void* menus, void* edx, void* fid);
int __fastcall detChallengeFilter(void* menus, void* edx, void* fid);
Patch g_patches[] = {
    {kReplayFilter, reinterpret_cast<void*>(&detReplayFilter), {}, false},
    {kChallengeFilterThunk, reinterpret_cast<void*>(&detChallengeFilter), {}, false},
};

uintptr_t at(uintptr_t link) { return link + g_delta; }

// ------------------------------------------------------------------ the filters (game thread, inside the game's list code)

void refreshMapNames() {
    uint32_t count = 0;
    rd32(g_infos, &count);
    const DWORD now = GetTickCount();
    if (count == g_mapNamesCount && now - g_mapNamesAt < 2000) return;
    g_mapNames.build(g_mem, g_infos);
    g_mapNamesCount = count;
    g_mapNamesAt = now;
}

bool replayMatches(uintptr_t info) {
    try {
        refreshMapNames();
        Entry e;
        if (!readReplay(g_mem, g_nameTable, &g_mapNames, info, &e)) return true; // unreadable: the game's answer stands
        return matchFolded(g_replayQuery, haystackOf(e));
    } catch (...) {
        InterlockedIncrement(&g_matchErrors);
        return true;
    }
}

bool mapMatches(uintptr_t info) {
    try {
        Entry e;
        if (!readMap(g_mem, g_nameTable, info, &e)) return true;
        return matchFolded(g_mapQuery, haystackOf(e));
    } catch (...) {
        InterlockedIncrement(&g_matchErrors);
        return true;
    }
}

int __fastcall detReplayFilter(void* /*menus*/, void* /*edx*/, void* fid) {
    // the game's function: `return fid->+0x54 == 0`
    uint32_t hidden = 1;
    if (!rd32(reinterpret_cast<uintptr_t>(fid) + kReplayHidden, &hidden) || hidden != 0) return 0;
    if (!g_active || g_replayQuery.empty()) return 1;
    return replayMatches(reinterpret_cast<uintptr_t>(fid)) ? 1 : 0;
}

// The game's filter without its own text test: the text's length is 0 for this one call.
int callWithoutText(void* menus, void* fid, uint32_t len) {
    volatile uint32_t* slot = reinterpret_cast<volatile uint32_t*>(reinterpret_cast<uintptr_t>(menus) + kMenusFilterLen);
    int r = 0;
    *slot = 0;
    __try {
        r = g_origChallenge(menus, fid);
    } __finally {
        *slot = len;
    }
    return r;
}

int __fastcall detChallengeFilter(void* menus, void* /*edx*/, void* fid) {
    if (!g_active) return g_origChallenge(menus, fid);
    const uintptr_t m = reinterpret_cast<uintptr_t>(menus);
    uint32_t len = 0, text = 0;
    if (!rd32(m + kMenusFilterLen, &len) || len == 0 || len > kMaxText || !rd32(m + kMenusFilterText, &text))
        return g_origChallenge(menus, fid);
    if (len != g_mapTextLen || text != g_mapTextPtr) {
        std::string s(len, '\0');
        if (!copyBytes(&s[0], text, len)) return g_origChallenge(menus, fid);
        g_mapTextLen = len;
        g_mapTextPtr = text;
        if (s != g_mapText) {
            g_mapText = s;
            g_mapQuery = parseQuery(widen(s.data(), s.size()));
            HLOG("browser search: track list filtered by the game's own search: \"%s\" (%zu words)", s.c_str(), g_mapQuery.words.size());
        }
    }
    if (g_mapQuery.empty()) return g_origChallenge(menus, fid);
    if (!callWithoutText(menus, fid, len)) return 0;
    return mapMatches(reinterpret_cast<uintptr_t>(fid)) ? 1 : 0;
}

// ------------------------------------------------------------------ hooks in and out

bool patch(uintptr_t target, const uint8_t* bytes, size_t n) {
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(target), n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(reinterpret_cast<void*>(target), bytes, n);
    VirtualProtect(reinterpret_cast<void*>(target), n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(target), n);
    return true;
}

// The build whose every site matches the running exe; why: what differed (first site of each build).
const Build* findBuild(std::string* why) {
    size_t n = 0;
    const Build* b = builds(&n);
    std::string diff;
    for (size_t i = 0; i < n; i++) {
        bool all = true;
        for (int k = 0; k < kSiteCount && all; k++) {
            const Site& s = b[i].sites[k];
            uint8_t mem[136];
            if (!copyBytes(mem, at(s.link), s.len) || !siteMatches(s, mem, g_delta)) {
                all = false;
                char buf[200];
                snprintf(buf, sizeof(buf), "%s%s: %s at %08X %s", diff.empty() ? "" : "; ", b[i].name, s.name, static_cast<unsigned>(s.link),
                         mem[0] == 0xe9 && s.bytes[0] != 0xe9 ? "is hooked by another mod" : "differs");
                diff += buf;
            }
        }
        if (all) return &b[i];
    }
    *why = diff;
    return nullptr;
}

bool installHooks(std::string* why) {
    for (Patch& p : g_patches) {
        const uintptr_t target = at(g_build->sites[p.site].link);
        memcpy(p.saved, reinterpret_cast<const void*>(target), kHookLen);
        uint8_t jmp[kHookLen] = {0xe9};
        const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(p.detour) - (target + 5));
        memcpy(jmp + 1, &rel, 4);
        if (!patch(target, jmp, kHookLen)) {
            *why = std::string("cannot write the code of ") + g_build->sites[p.site].name;
            return false;
        }
        p.in = true;
    }
    return true;
}

// Original bytes back where our jump still is (another mod may have hooked over it: then it stays, and our detour
// does what the game's code does while g_active is 0).
void removeHooks() {
    for (Patch& p : g_patches) {
        if (!p.in) continue;
        const uintptr_t target = at(g_build->sites[p.site].link);
        uint8_t now[5];
        if (!copyBytes(now, target, 5) || now[0] != 0xe9) continue;
        int32_t rel;
        memcpy(&rel, now + 1, 4);
        if (target + 5 + rel != reinterpret_cast<uintptr_t>(p.detour)) continue;
        if (patch(target, p.saved, kHookLen)) p.in = false;
    }
}

bool cpLoaded() { return state().competitionPatch || GetModuleHandleW(L"TMCompPatch.dll") != nullptr; }

bool install() {
    if (cpLoaded()) {
        g_status = "off: Competition Patch";
        HLOG("browser search: Competition Patch is loaded: off, nothing hooked");
        g_gaveUp = true;
        return false;
    }
    void* exe = GetModuleHandleW(nullptr);
    g_delta = reinterpret_cast<uintptr_t>(exe) - 0x00400000;
    std::string why;
    g_build = findBuild(&why);
    if (!g_build) {
        g_status = "off: game code not known";
        HWARN("browser search: the game's code is not the one I know (%s): off, nothing hooked", why.c_str());
        g_gaveUp = true;
        return false;
    }
    const Site* s = g_build->sites;
    g_origChallenge = reinterpret_cast<FilterFn>(at(s[kChallengeFilter].link));
    g_redraw = reinterpret_cast<RedrawFn>(at(s[kReplayRedraw].link));
    g_askFilter = reinterpret_cast<AskFilterFn>(at(s[kAskStringFilterFn].link));
    g_ask = reinterpret_cast<AskStringFn>(at(s[kAskString].link));
    uint32_t v = 0;
    g_prompt = rd32(at(s[kAskStringFilter].link) + 1, &v) ? v : 0;    // push imm32 (relocated in memory)
    g_nameTable = rd32(at(s[kIdName].link) + kIdNameTableAt, &v) ? v : 0; // mov esi, [imm32]
    g_infos = at(g_build->challengeInfos);
    InterlockedExchange(&g_active, 1);
    if (!installHooks(&why)) {
        InterlockedExchange(&g_active, 0);
        removeHooks();
        g_status = "off: " + why;
        HERR("browser search: %s: off", why.c_str());
        g_gaveUp = true;
        return false;
    }
    g_installed = true;
    g_lastCpCheck = GetTickCount();
    g_status = "on";
    HLOG("browser search: on (%s): '/' searches the replay list with the game's own dialog, the track list's own '/' search "
         "matches every word, without accents, also files and authors",
         g_build->name);
    return true;
}

void uninstall(const char* why) {
    InterlockedExchange(&g_active, 0);
    removeHooks();
    g_installed = false;
    g_dialogOpen = false;
    g_replayQuery = Query();
    HLOG("browser search: off (%s), original code back", why);
}

// ------------------------------------------------------------------ the replay dialog

bool readDialogResult(uint32_t* result) { return g_dialogs && rd32(g_dialogs + kDialogsResult, result); }

// A dialog of the game waits for an answer (AskString/AskYesNo set the result to 0 when they open one).
bool gameDialogPending() {
    uint32_t result = 1;
    return readDialogResult(&result) && result == 0;
}

// The track list: '/' is the game's own key there. On a keyboard where the game does not see a '/' (it reads its own
// key map), the game's function that '/' calls is called instead, a few frames later and only when no dialog came up.
void mapSearchFallback(const Screen& sc) {
    int r = 0;
    __try {
        r = g_askFilter(reinterpret_cast<void*>(sc.menus));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        r = -1;
    }
    if (r < 0) {
        HERR("browser search: the game's track search failed: off for this start");
        g_gaveUp = true;
        uninstall("error");
        return;
    }
    HLOG("browser search: the game did not open its track search on '/': opened it");
}

void redrawReplays(uintptr_t menus) {
    __try {
        g_redraw(reinterpret_cast<void*>(menus));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        HERR("browser search: the replay list's redraw failed: off for this start");
        g_gaveUp = true;
        uninstall("error");
    }
}

bool callAsk(uintptr_t dialogs, const FastStringInt* prompt, const FastStringInt* start) {
    __try {
        g_ask(reinterpret_cast<void*>(dialogs), prompt, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0, start, 0xffffffffu, 0, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void openReplayDialog(const Screen& sc) {
    uint32_t len = 0;
    // the game's own prompt text (the track list's dialog): L"Search filter:" at g_prompt
    const wchar_t* text = reinterpret_cast<const wchar_t*>(g_prompt);
    for (len = 0; len < 64; len++) {
        wchar_t c = 0;
        if (!copyBytes(&c, g_prompt + len * 2, 2)) {
            len = 0;
            break;
        }
        if (!c) break;
    }
    static const wchar_t kOwn[] = L"Search filter:";
    FastStringInt prompt = len ? FastStringInt{len, text} : FastStringInt{static_cast<uint32_t>(wcslen(kOwn)), kOwn};
    static std::wstring s_start; // the game copies it; kept alive anyway
    s_start = g_replayQuery.text;
    const FastStringInt start{static_cast<uint32_t>(s_start.size()), s_start.c_str()};
    if (!callAsk(sc.dialogs, &prompt, &start)) {
        HERR("browser search: the game's dialog failed: off for this start");
        g_gaveUp = true;
        uninstall("error");
        return;
    }
    uint32_t result = 1, menu = 0, shown = 0;
    readDialogResult(&result);
    if (result == 0 && rd32(sc.dialogs + kDialogsMenu, &menu) && rd32(menu + kMenuShown, &shown) && shown) {
        g_dialogOpen = true;
        g_menus = sc.menus;
        HLOG("browser search: replay search dialog open");
    } else {
        HWARN("browser search: the game did not show its dialog (result %u, shown %u)", result, shown);
    }
}

void dialogStep() {
    uint32_t result = 0;
    if (!readDialogResult(&result)) {
        g_dialogOpen = false;
        return;
    }
    if (result == 0) return; // still open
    g_dialogOpen = false;
    if (result != 1) {
        HLOG("browser search: replay search closed without Ok");
        return;
    }
    std::wstring typed;
    if (!readWide(g_mem, g_dialogs + kDialogsString, &typed)) {
        HWARN("browser search: the dialog's text could not be read");
        return;
    }
    g_replayQuery = parseQuery(typed);
    hostSetSettingInt("BrowserSearchUsed", 1);
    HLOG("browser search: replay list: \"%s\" (%zu words)", narrow(g_replayQuery.text).c_str(), g_replayQuery.words.size());
    g_mapNamesCount = 0xffffffffu; // fresh map names for this search
    // the list again, as the game builds it after Flatten or a folder change (the dialog is gone by now)
    GameMem mem;
    Screen sc;
    void* app = gamectl::appObject();
    if (app && readScreen(mem, reinterpret_cast<uintptr_t>(app), g_nameTable, &sc) && sc.kind == Kind::Replays && sc.menus == g_menus) {
        redrawReplays(sc.menus);
        if (!g_replayQuery.empty()) {
            uint32_t count = 0;
            rd32(sc.menus + 0x510, &count); // MenuReplay_ReplaysCount
            HLOG("browser search: %u entries listed", count);
        }
    } else {
        HLOG("browser search: the replay list is no longer shown: the search applies when it is built again");
    }
}

void toast(const std::string& title, const std::string& text) {
    HorizonToast t = {};
    t.size = sizeof(t);
    t.kind = HORIZON_TOAST_INFO;
    t.title = title.c_str();
    t.text = text.c_str();
    t.duration_ms = 6000;
    toastsPush("host", t);
}

// A list came on screen: say how to search (until the first search), or that a search is active.
void screenEntered(Kind k, const Screen& sc) {
    std::string active;
    if (k == Kind::Replays) active = narrow(g_replayQuery.text);
    else {
        std::string s;
        uint32_t len = 0;
        if (rd32(sc.menus + kMenusFilterLen, &len) && len && readUtf8(g_mem, sc.menus + kMenusFilterLen, &s)) active = s;
    }
    if (!active.empty()) {
        toast("Search: " + active, "Press / to change it.");
        return;
    }
    if (!g_tipShown && hostSettingInt("BrowserSearchUsed", 0) == 0) {
        g_tipShown = true;
        toast("Press / to search", "Name, player, author or time.");
    }
}

} // namespace

// ------------------------------------------------------------------ host side

void browserSearchStart() {
    if (g_started) return;
    g_started = true;
    const HostState& s = state();
    if (!(s.game.game & HORIZON_GAME_FOREVER)) return;
    if (s.safeMode) {
        g_status = "off: safe mode";
        g_gaveUp = true;
        HLOG("browser search: safe mode (Shift at the start): off, nothing hooked");
        return;
    }
    g_want = onFromSetting(hostSettingInt("BrowserSearch", kSettingDefault));
    if (!g_want) {
        g_status = "off";
        HLOG("browser search: off (host.json BrowserSearch=0): nothing hooked");
    }
}

void browserSearchKeyMessage(unsigned msg, uintptr_t w, intptr_t l) {
    if (msg != WM_KEYDOWN || !g_installed || ((l >> 30) & 1)) return; // a press, not a repeat
    bool slash = w == VK_DIVIDE;
    if (!slash) {
        const SHORT scan = VkKeyScanExW(L'/', GetKeyboardLayout(0));
        if (scan != -1 && (w & 0xff) == static_cast<uintptr_t>(scan & 0xff)) {
            const int mods = (scan >> 8) & 7;
            const bool shift = GetKeyState(VK_SHIFT) < 0, ctrl = GetKeyState(VK_CONTROL) < 0, alt = GetKeyState(VK_MENU) < 0;
            slash = shift == ((mods & 1) != 0) && ctrl == ((mods & 2) != 0) && alt == ((mods & 4) != 0);
        }
    }
    if (slash) InterlockedExchange(&g_slash, 1);
}

void browserSearchFrame() {
    if (!g_started || g_gaveUp) {
        InterlockedExchange(&g_slash, 0);
        return;
    }
    if (!g_installed) {
        InterlockedExchange(&g_slash, 0);
        if (g_want) install();
        return;
    }
    const DWORD now = GetTickCount();
    if (now - g_lastCpCheck >= 1000) {
        g_lastCpCheck = now;
        if (cpLoaded()) {
            g_gaveUp = true;
            g_status = "off: Competition Patch";
            uninstall("Competition Patch showed up");
            return;
        }
    }
    const LONG slash = InterlockedExchange(&g_slash, 0);
    void* app = gamectl::appObject();
    Screen sc;
    if (!app || !readScreen(g_mem, reinterpret_cast<uintptr_t>(app), g_nameTable, &sc)) sc = Screen();
    g_dialogs = sc.dialogs;
    if (sc.mainShown && sc.frameName != g_lastFrame) {
        g_lastFrame = sc.frameName;
        HLOG("browser search: menu frame %s%s", sc.frameName.empty() ? "(no name)" : sc.frameName.c_str(),
             sc.kind == Kind::Maps ? " (track list)" : sc.kind == Kind::Replays ? " (replay list)" : "");
    }
    const Kind shown = sc.mainShown && !sc.dialog ? sc.kind : Kind::None;
    if (shown != Kind::None && shown != g_lastKind) screenEntered(shown, sc);
    if (sc.mainShown && !sc.dialog) g_lastKind = sc.kind;
    else if (!sc.mainShown) g_lastKind = Kind::None;
    if (g_dialogOpen) {
        dialogStep();
        return;
    }
    // the screen check above is the real one (the main menu shows the list, nothing in front); the game state only
    // rules out a race, an editor and a replay (it says Loading while the last map is still set)
    const HorizonGameState gs = game().gameState();
    const bool inRun = gs == HORIZON_STATE_SOLO_RACE || gs == HORIZON_STATE_NET_RACE || gs == HORIZON_STATE_END_RACE ||
                       gs == HORIZON_STATE_EDITOR || gs == HORIZON_STATE_REPLAY;
    const bool allowed = !menuOpen() && !layoutModeOn() && !game().isOnline() && !inRun;
    if (g_mapSlashWait > 0) {
        if (shown != Kind::Maps || gameDialogPending() || !allowed) g_mapSlashWait = 0; // the game took it, or gone
        else if (--g_mapSlashWait == 0) mapSearchFallback(sc);
    }
    if (!slash || !allowed || gameDialogPending()) return;
    if (shown == Kind::Replays) openReplayDialog(sc);
    else if (shown == Kind::Maps) g_mapSlashWait = 4;
}

void browserSearchSetOn(bool on) {
    hostSetSettingInt("BrowserSearch", on ? 1 : 0);
    HLOG("menu: search in lists %s", on ? "on" : "off");
    if (on == g_want) return;
    g_want = on;
    if (!on && g_installed) {
        // the replay list without the search again when it is on screen now (the hook is out: the game's own filter)
        void* app = gamectl::appObject();
        Screen sc;
        const bool replays = app && readScreen(g_mem, reinterpret_cast<uintptr_t>(app), g_nameTable, &sc) && sc.kind == Kind::Replays &&
                             !g_replayQuery.empty();
        uninstall("switched off");
        g_status = "off";
        if (replays && !cpLoaded()) redrawReplays(sc.menus);
    } else if (on && !g_installed && !g_gaveUp) {
        g_status = "starting";
    }
}

int browserSearchSetting() { return onFromSetting(hostSettingInt("BrowserSearch", kSettingDefault)) ? 1 : 0; }

std::string browserSearchStatus() {
    if (!g_installed) return g_status;
    char buf[200];
    snprintf(buf, sizeof(buf), "on; replay search \"%s\"", narrow(g_replayQuery.text).c_str());
    return buf;
}

} // namespace horizon

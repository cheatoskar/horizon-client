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
// - The search bar (since 2026-12-18): a field over the orange title of both lists, drawn by Horizon (ImGui) at the
//   place of the game's own controls, in the game's own list font (gamefont.h), with the order buttons (two in the
//   replay title, one switch in the track list's free path-row slot). '/' puts the cursor into it; the dialogs stay
//   for a list frame without the controls I measured. Tracks: the bar's search is the host's own (the game's filter
//   text is not written); it wins while the game's text is the one it found, the game's dialog after it wins again.
//
// Writes to game memory: two jumps (5 bytes each: ReplayRecordInfosFilter's first bytes, the CTrackManiaMenus jump's
// target), put back when it is switched off or Competition Patch shows up; the game's track filter length, 0 for the
// duration of one call of the game's filter and restored right after. Game functions called: AskString (the replay
// dialog), MenuReplay_FilterAndRedraw, MenuChooseChallenge_InitChallengeInfos (the track list built again after a
// search or an order change from the bar, what the game calls after its own dialog), the controls' GetLocation (read
// only) and, when the game did not take '/' on the track list, the function '/' calls there
// (MenuChooseChallenge_AskStringFilter); on the game thread from the frame, only on the main menu's list without
// a dialog in front, offline, not in a race, an editor or a replay. Nothing touches a race, the network, physics, input or timing.
#include "host/host.h"

#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <cstdlib>
#include <set>
#include <string>
#include <unordered_map>

#include "common/util.h"
#include "gamectl/gamectl.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "horizon_ui/ui.h"
#include "host/game/browsersearch_core.h"
#include "host/game/browsersearch_sites.h"
#include "host/game/browsersearch_draw.h"
#include "host/game/gamefont.h"
#include "host/game/trackindex_core.h"
#include "host/toasts.h"

namespace horizon {
namespace {

using namespace bsearch;

using FilterFn = int(__thiscall*)(void* menus, void* fid);
using RedrawFn = void(__thiscall*)(void* menus);
using AskFilterFn = int(__thiscall*)(void* menus);
using CompareFn = int(__cdecl*)(void* const* a, void* const* b);
using GetLocationFn = const float*(__thiscall*)(void* mobil, void* sector);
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
RedrawFn g_mapRedraw = nullptr; // MenuChooseChallenge_InitChallengeInfos
AskFilterFn g_askFilter = nullptr;
CompareFn g_origCompare = nullptr;
GetLocationFn g_getLocation = nullptr;
uintptr_t g_picker = 0;       // &CControlBase::s_PickerManager (layout log)
uintptr_t g_replayInfos = 0;  // &s_ReplayRecordInfos
// the order switch: the operand of FilterGameFidsForDisplay's `push sCompareNames`
uintptr_t g_sortImmAt = 0;
uint32_t g_sortSaved = 0;
bool g_sortIn = false;
volatile LONG g_orderReplays = 0, g_orderMaps = 0; // Order values
uintptr_t g_vtReplay = 0, g_vtMap = 0;              // method tables of the two info classes (learnt from the lists)
std::unordered_map<uintptr_t, uint64_t> g_mtimes;   // info -> last write time, for one sort
DWORD g_mtimesAt = 0;
tindex::FidLayout g_fidLayout;
// layout log: the replay list's controls and a few pointer samples, once per start
bool g_layoutLogged = false;
int g_pickerSamples = 0;
POINT g_lastSample = {-10000, -10000};
AskStringFn g_ask = nullptr;
uintptr_t g_prompt = 0;    // the game's L"Search filter:"
uintptr_t g_nameTable = 0; // &CMwId::s_NameTable
uintptr_t g_infos = 0;     // &s_ChallengeInfos

Query g_replayQuery;
// the game's own track filter text, parsed once per change
uint32_t g_mapTextLen = 0, g_mapTextPtr = 0;
std::string g_mapText;
Query g_mapQuery;
// the search bar's track search: it wins while the game's own filter text is still the one it found (g_mapGameAtBar)
Query g_mapBarQuery;
bool g_mapBarSet = false;
std::string g_mapGameAtBar;
bool g_barVisible = false; // the search bar shows this frame (game thread, read by the draw; below)
constexpr uint32_t kMenusMapCount = 0x134; // tracks listed (InitChallengeInfos counts them; read for the log only)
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
    const bool haveText = rd32(m + kMenusFilterLen, &len) && len > 0 && len <= kMaxText && rd32(m + kMenusFilterText, &text);
    if (!haveText) {
        if (g_mapTextLen || !g_mapText.empty()) {
            g_mapTextLen = g_mapTextPtr = 0;
            g_mapText.clear();
            g_mapQuery = Query();
        }
    } else if (len != g_mapTextLen || text != g_mapTextPtr) {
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
    // the bar's search while the game's own text is the one the bar replaced; else the game's text the host's way
    const bool barWins = g_mapBarSet && g_mapText == g_mapGameAtBar;
    const Query& q = barWins ? g_mapBarQuery : g_mapQuery;
    if (q.empty() && !(barWins && haveText)) return g_origChallenge(menus, fid);
    if (haveText) {
        if (!callWithoutText(menus, fid, len)) return 0;
    } else if (!g_origChallenge(menus, fid)) {
        return 0;
    }
    return q.empty() || mapMatches(reinterpret_cast<uintptr_t>(fid)) ? 1 : 0;
}

// ------------------------------------------------------------------ the order (comparator of the game's QSort)

class TindexMem final : public tindex::Mem {
public:
    bool read32(uintptr_t addr, uint32_t* out) override { return rd32(addr, out); }
    bool readWide(uintptr_t addr, uint32_t len, wchar_t* out) override { return copyBytes(out, addr, len * sizeof(wchar_t)); }
};

uint64_t infoTime(uintptr_t info) {
    auto it = g_mtimes.find(info);
    if (it != g_mtimes.end()) return it->second;
    uint64_t t = 0;
    uint32_t file = 0;
    TindexMem m;
    std::wstring path;
    tindex::Stat st;
    if (rd32(info + kFidFile, &file) && file > 0x10000 && tindex::fidPath(m, g_fidLayout, file, &path) && tindex::statPath(path.c_str(), &st))
        t = st.mtime;
    g_mtimes[info] = t;
    return t;
}

// The method table of the first file entry (not a folder) of a list {count, items}: which class its infos are.
uintptr_t learnVt(uintptr_t list) {
    uint32_t count = 0, items = 0;
    if (!rd32(list, &count) || !rd32(list + 4, &items)) return 0;
    for (uint32_t i = 0; i < count && i < 256; i++) {
        uint32_t info = 0, folder = 1, vt = 0;
        if (rd32(items + i * 4, &info) && rd32(info + kFidFolder, &folder) && !folder && rd32(info, &vt)) return vt;
    }
    return 0;
}

Order orderOf(uintptr_t info) {
    uint32_t vt = 0;
    if (!rd32(info, &vt)) return Order::Name;
    if (!g_vtReplay) g_vtReplay = learnVt(g_replayInfos);
    if (!g_vtMap) g_vtMap = learnVt(g_infos);
    if (vt && vt == g_vtReplay) return static_cast<Order>(InterlockedCompareExchange(&g_orderReplays, 0, 0));
    if (vt && vt == g_vtMap) return static_cast<Order>(InterlockedCompareExchange(&g_orderMaps, 0, 0));
    return Order::Name;
}

int compareInfos(void* const* a, void* const* b, int nameCmp) {
    const uintptr_t ia = reinterpret_cast<uintptr_t>(*a), ib = reinterpret_cast<uintptr_t>(*b);
    const Order o = orderOf(ia);
    if (o == Order::Name) return nameCmp;
    uint32_t fa = 1, fb = 1;
    rd32(ia + kFidFolder, &fa);
    rd32(ib + kFidFolder, &fb);
    if (fa || fb) return nameCmp;
    const DWORD now = GetTickCount();
    if (now - g_mtimesAt > 1000) g_mtimes.clear(); // a new sort: files may have changed since the last one
    g_mtimesAt = now;
    return compareEntries(o, false, false, nameCmp, infoTime(ia), infoTime(ib));
}

int __cdecl detCompare(void* const* a, void* const* b) {
    const int nameCmp = g_origCompare(a, b);
    if (!g_active) return nameCmp;
    try {
        return compareInfos(a, b, nameCmp);
    } catch (...) {
        InterlockedIncrement(&g_matchErrors);
        return nameCmp;
    }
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
    // the order: the operand of `push sCompareNames` points at our comparator (which calls the game's)
    g_sortImmAt = at(g_build->sites[kSortPush].link) + kSortPushImm;
    memcpy(&g_sortSaved, reinterpret_cast<const void*>(g_sortImmAt), 4);
    const uint32_t ours = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&detCompare));
    if (!patch(g_sortImmAt, reinterpret_cast<const uint8_t*>(&ours), 4)) {
        *why = "cannot write the code of the list sort";
        return false;
    }
    g_sortIn = true;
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
    if (g_sortIn) {
        uint32_t now = 0;
        const uint32_t ours = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&detCompare));
        if (rd32(g_sortImmAt, &now) && now == ours && patch(g_sortImmAt, reinterpret_cast<const uint8_t*>(&g_sortSaved), 4)) g_sortIn = false;
    }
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
    uint32_t v = 0;
    // the method tables' +0x98 must be the GetFullName functions the table checked (the file paths for the order)
    if (!rd32(at(g_build->vtFolder) + 0x98, &v) || v != at(s[kFolderFullName].link) || !rd32(at(g_build->vtDrive) + 0x98, &v) ||
        v != at(s[kDriveFullName].link)) {
        g_status = "off: game code not known";
        HWARN("browser search: the folder method tables are not the ones I know: off, nothing hooked");
        g_gaveUp = true;
        return false;
    }
    g_origChallenge = reinterpret_cast<FilterFn>(at(s[kChallengeFilter].link));
    g_redraw = reinterpret_cast<RedrawFn>(at(s[kReplayRedraw].link));
    g_mapRedraw = reinterpret_cast<RedrawFn>(at(s[kChallengeRedraw].link));
    g_askFilter = reinterpret_cast<AskFilterFn>(at(s[kAskStringFilterFn].link));
    g_origCompare = reinterpret_cast<CompareFn>(at(s[kCompareNames].link));
    g_getLocation = reinterpret_cast<GetLocationFn>(at(s[kGetLocation].link));
    g_picker = rd32(at(s[kMousePosInZone].link) + kPickerAt, &v) ? v : 0;
    g_replayInfos = at(g_build->replayInfos);
    g_fidLayout.vtFolder = at(g_build->vtFolder);
    g_fidLayout.vtDrive = at(g_build->vtDrive);
    g_orderReplays = static_cast<LONG>(orderFromSetting(hostSettingInt("BrowserOrderReplays", 0)));
    g_orderMaps = static_cast<LONG>(orderFromSetting(hostSettingInt("BrowserOrderMaps", 0)));
    g_ask = reinterpret_cast<AskStringFn>(at(s[kAskString].link));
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
         "matches every word, without accents, also files and authors; replays %s, tracks %s",
         g_build->name, orderText(static_cast<Order>(g_orderReplays)), orderText(static_cast<Order>(g_orderMaps)));
    return true;
}

void uninstall(const char* why) {
    InterlockedExchange(&g_active, 0);
    removeHooks();
    g_installed = false;
    g_dialogOpen = false;
    g_replayQuery = Query();
    g_mapBarQuery = Query();
    g_mapBarSet = false;
    g_mapGameAtBar.clear();
    g_barVisible = false;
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

void redrawMaps(uintptr_t menus) {
    __try {
        g_mapRedraw(reinterpret_cast<void*>(menus));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        HERR("browser search: the track list's rebuild failed: off for this start");
        g_gaveUp = true;
        uninstall("error");
    }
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

// ------------------------------------------------------------------ layout log (read only, for a search bar in the list)
// Once per start, when the replay list is first shown: every control of its frame with its name, class, box and
// place, the menu's camera values, and later a few pointer samples (window pixels next to the game's own picker
// values). From that log and a screenshot the place of a bar in the game's own frame can be worked out.

uint32_t classIdOf(uintptr_t ctl) {
    uint32_t id = 0;
    __try {
        const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(ctl);
        id = reinterpret_cast<uint32_t(__thiscall*)(void*)>(*reinterpret_cast<const uintptr_t*>(vt + 0xc))(reinterpret_cast<void*>(ctl));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        id = 0;
    }
    return id;
}

bool locationOf(uintptr_t ctl, float out[12]) {
    __try {
        const float* m = g_getLocation(reinterpret_cast<void*>(ctl), nullptr);
        if (!m) return false;
        memcpy(out, m, 12 * sizeof(float));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// MwIsKindOf (method +0x10) of CControlContainer (0x07002000): its children are at +0x144 {count, items}.
bool isContainer(uintptr_t ctl) {
    int r = 0;
    __try {
        const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(ctl);
        r = reinterpret_cast<int(__thiscall*)(void*, uint32_t)>(*reinterpret_cast<const uintptr_t*>(vt + 0x10))(reinterpret_cast<void*>(ctl), 0x07002000u);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        r = 0;
    }
    return r != 0;
}

void logControl(uintptr_t ctl, int depth, int* budget) {
    if (--*budget < 0 || depth > 5) return; // 5: the title row's labels
    std::string name;
    uint32_t id = 0;
    rd32(ctl + kNodId, &id);
    if (!idName(g_mem, g_nameTable, id, &name)) name = "-";
    const uint32_t cls = classIdOf(ctl);
    float box[6] = {}, loc[12] = {};
    copyBytes(box, ctl + 0x94, sizeof(box));
    const bool haveLoc = locationOf(ctl, loc);
    uint32_t flags = 0;
    rd32(ctl + 0xfc, &flags);
    HLOG("browser search: layout %*s%s class %08X flags %08X box c(%.4f %.4f %.4f) h(%.4f %.4f %.4f) at %s(%.4f %.4f %.4f) scale(%.3f %.3f)",
         depth * 2, "", name.c_str(), cls, flags, box[0], box[1], box[2], box[3], box[4], box[5], haveLoc ? "" : "? ",
         loc[9], loc[10], loc[11], loc[0], loc[4]);
    uint32_t count = 0, items = 0;
    if (!isContainer(ctl) || !rd32(ctl + 0x144, &count) || count > 64 || !rd32(ctl + 0x148, &items)) return;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t child = 0;
        if (rd32(items + i * 4, &child) && child > 0x10000) logControl(child, depth + 1, budget);
    }
}

void logLayout(const Screen& sc) {
    static std::set<std::string> s_logged; // each list frame once per start
    if (!g_getLocation || !s_logged.insert(sc.frameName).second) return;
    if (sc.kind == Kind::Replays) g_layoutLogged = true; // the pointer samples follow
    RECT rc = {};
    HWND w = overlayWindow();
    if (w) GetClientRect(w, &rc);
    uint32_t main = 0;
    rd32(sc.menus + kMenusMainMenu, &main);
    float cam[3] = {};
    uint32_t is3d = 0;
    copyBytes(cam, main + 0xc8, sizeof(cam));
    rd32(main + 0xb4, &is3d);
    HLOG("browser search: layout of %s, window %ldx%ld, menu 3d %u fov %.4f near %.4f far %.4f", sc.frameName.c_str(), rc.right, rc.bottom,
         is3d, cam[0], cam[1], cam[2]);
    int budget = 120;
    logControl(sc.frame, 0, &budget);
    g_pickerSamples = 0;
}

// While the replay list is shown and the pointer moves: up to 12 samples of the window position and the game's picker.
void samplePicker() {
    if (!g_layoutLogged || g_pickerSamples >= 12 || !g_picker) return;
    HWND w = overlayWindow();
    POINT p;
    if (!w || !GetCursorPos(&p) || !ScreenToClient(w, &p)) return;
    if (labs(p.x - g_lastSample.x) + labs(p.y - g_lastSample.y) < 60) return;
    g_lastSample = p;
    uint32_t pm = 0, tree = 0;
    float mouse[2] = {}, picked[3] = {};
    if (!rd32(g_picker, &pm) || pm < 0x10000) return;
    copyBytes(mouse, pm + 0x450, sizeof(mouse));
    copyBytes(picked, pm + 0x49c, sizeof(picked));
    rd32(pm + 0x104, &tree);
    g_pickerSamples++;
    HLOG("browser search: pointer %ld,%ld picker (%.4f %.4f) picked (%.4f %.4f %.4f) tree %08X", p.x, p.y, mouse[0], mouse[1], picked[0], picked[1],
         picked[2], tree);
}

// A list came on screen: say how to search (until the first search), or that a search is active.
void screenEntered(Kind k, const Screen& sc) {
    if (g_barVisible) return; // the bar shows the search itself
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

// ------------------------------------------------------------------ the search bar in the lists' titles
// Drawn by Horizon over the game's orange title bar of the replay and the track list (no game memory written for it),
// placed from the game's own controls every frame (FrameHeader: the title row, QuadBgNavBar: the path row's width,
// the title label's text, ButtonSelectAll's free slot) and the menu's mapping to the window (browsersearch_core.h).
// Typing filters the list after a short pause; '/' puts the cursor into it. Text in the game's own list font
// (gamefont.h) when its file is the one I know.

struct BarControls {
    uintptr_t frame = 0, header = 0, navBar = 0, selectAll = 0;
    uint32_t headerId = 0, navBarId = 0, selectAllId = 0;
    int titleChars = 0, titleTries = 0;
};
BarControls g_barCtl;
Kind g_barKind = Kind::None;
BarInput g_barIn;          // where, this frame
char g_barText[256] = {};
bool g_barTextInit = false;
std::wstring g_barSeen; // the search the field shows (trimmed): another one (the game's dialog) is copied into it
bool g_barPending = false, g_barApplyNow = false, g_barFocusReq = false, g_barHovered = false;
DWORD g_barChangedAt = 0;
int g_barOrderReq = -1; // a click on an order button, done in the next frame (0 name, 1 newest)
uintptr_t g_barMenus = 0;
bool g_barLogged = false;

constexpr uint32_t kClassLabel = 0x07006000; // CControlLabel
constexpr uint32_t kLabelText = 0x130;       // CControlLabel: its text, CFastStringInt {length, wchar_t*}

uintptr_t findControl(uintptr_t ctl, const char* name, int depth) {
    if (depth > 5 || ctl < 0x10000) return 0;
    std::string n;
    uint32_t id = 0;
    if (rd32(ctl + kNodId, &id) && idName(g_mem, g_nameTable, id, &n) && n == name) return ctl;
    uint32_t count = 0, items = 0;
    if (!isContainer(ctl) || !rd32(ctl + 0x144, &count) || count > 64 || !rd32(ctl + 0x148, &items)) return 0;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t child = 0;
        if (!rd32(items + i * 4, &child)) continue;
        if (const uintptr_t f = findControl(child, name, depth + 1)) return f;
    }
    return 0;
}

bool controlShown(uintptr_t ctl) {
    uint32_t flags = 1;
    return rd32(ctl + 0xfc, &flags) && (flags & 1) == 0; // CControlBase::GetIsVisible: bit 0 clear
}

// The longest text with a letter among the labels in the title row: the title ("Replays", "Available challenges:").
int titleLetters(uintptr_t ctl, int depth) {
    if (depth > 2 || ctl < 0x10000) return 0;
    int best = 0;
    if (classIdOf(ctl) == kClassLabel && controlShown(ctl)) {
        uint32_t len = 0, text = 0;
        wchar_t buf[128];
        if (rd32(ctl + kLabelText, &len) && len > 0 && len < 128 && rd32(ctl + kLabelText + 4, &text) && copyBytes(buf, text, len * 2)) {
            bool letter = false;
            for (uint32_t i = 0; i < len; i++) letter = letter || iswalpha(buf[i]);
            if (letter) best = visibleLetters(buf, len);
        }
    }
    uint32_t count = 0, items = 0;
    if (!isContainer(ctl) || !rd32(ctl + 0x144, &count) || count > 64 || !rd32(ctl + 0x148, &items)) return best;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t child = 0;
        if (rd32(items + i * 4, &child)) best = std::max(best, titleLetters(child, depth + 1));
    }
    return best;
}

bool rectOf(uintptr_t ctl, MenuRect* out) {
    float box[6] = {}, loc[12] = {};
    if (!copyBytes(box, ctl + 0x94, sizeof(box)) || !locationOf(ctl, loc)) return false;
    if (box[3] <= 0.0f || box[4] <= 0.0f || box[3] > 2.0f || box[4] > 2.0f) return false;
    *out = controlRect(loc[9], loc[10], box);
    return true;
}

bool sameId(uintptr_t ctl, uint32_t want) {
    uint32_t id = 0;
    return ctl && rd32(ctl + kNodId, &id) && id == want;
}

// The bar's place for this frame; false when the frame lacks the controls I measured (then '/' stays the dialog).
bool placeBar(const Screen& sc) {
    if (sc.frame != g_barCtl.frame) {
        g_barCtl = BarControls();
        g_barCtl.frame = sc.frame;
        g_barCtl.header = findControl(sc.frame, "FrameHeader", 0);
        g_barCtl.navBar = findControl(sc.frame, "QuadBgNavBar", 0);
        g_barCtl.selectAll = findControl(sc.frame, "ButtonSelectAll", 0);
        if (g_barCtl.header) rd32(g_barCtl.header + kNodId, &g_barCtl.headerId);
        if (g_barCtl.navBar) rd32(g_barCtl.navBar + kNodId, &g_barCtl.navBarId);
        if (g_barCtl.selectAll) rd32(g_barCtl.selectAll + kNodId, &g_barCtl.selectAllId);
        g_barLogged = false;
    }
    if (!sameId(g_barCtl.header, g_barCtl.headerId) || !sameId(g_barCtl.navBar, g_barCtl.navBarId)) return false;
    BarInput in;
    if (!rectOf(g_barCtl.header, &in.header) || !rectOf(g_barCtl.navBar, &in.navBar)) return false;
    if (g_barCtl.titleChars == 0 && g_barCtl.titleTries < 60) {
        g_barCtl.titleTries++;
        g_barCtl.titleChars = titleLetters(g_barCtl.header, 0); // the label may get its text a few frames late
    }
    in.titleChars = g_barCtl.titleChars;
    in.startFrac = sc.kind == Kind::Maps ? 0.62f : 0.24f;
    // tracks: the order switch in the path row's free round slot (Select all, hidden outside the multi-track choice)
    in.slot = sc.kind == Kind::Maps && sameId(g_barCtl.selectAll, g_barCtl.selectAllId) && !controlShown(g_barCtl.selectAll) &&
              rectOf(g_barCtl.selectAll, &in.slotRect);
    g_barIn = in;
    if (!g_barLogged && (in.titleChars > 0 || g_barCtl.titleTries >= 60)) {
        g_barLogged = true;
        RECT rc = {};
        if (HWND w = overlayWindow()) GetClientRect(w, &rc);
        const BarLayout L = barLayout(in, static_cast<float>(rc.right), static_cast<float>(rc.bottom));
        HLOG("browser search: bar in %s's title at %.0f,%.0f-%.0f,%.0f, field %.0f-%.0f (window %ldx%ld, title %d letters), order %s%s",
             sc.frameName.c_str(), L.title.l, L.title.t, L.title.r, L.title.b, L.field.l, L.field.r, rc.right, rc.bottom, in.titleChars,
             L.buttons == 1 ? "switch in the path row" : "buttons in the title", L.ok ? "" : "; too small: not shown");
    }
    return true;
}

// The game's own track filter text (its dialog), UTF-8; "" when none.
std::string gameMapText(uintptr_t menus) {
    std::string s;
    uint32_t len = 0;
    if (rd32(menus + kMenusFilterLen, &len) && len > 0 && len <= kMaxText && readUtf8(g_mem, menus + kMenusFilterLen, &s)) return s;
    return std::string();
}

// The search the track list shows: the bar's while the game's own text is the one it replaced, else the game's.
std::wstring mapSearchShown(uintptr_t menus) {
    const std::string game = gameMapText(menus);
    if (g_mapBarSet && game == g_mapGameAtBar) return g_mapBarQuery.text;
    return parseQuery(widen(game.data(), game.size())).text;
}

void applyBar() {
    g_barPending = false;
    g_barApplyNow = false;
    const Query q = parseQuery(widen(g_barText, strnlen(g_barText, sizeof(g_barText))));
    g_barSeen = q.text; // the field keeps what was typed (spaces at the end too)
    if (g_barKind == Kind::Replays) {
        if (q.text == g_replayQuery.text) return;
        g_replayQuery = q;
        hostSetSettingInt("BrowserSearchUsed", 1);
        g_mapNamesCount = 0xffffffffu;
        HLOG("browser search: replay list: \"%s\" (%zu words, bar)", narrow(q.text).c_str(), q.words.size());
        redrawReplays(g_barMenus);
        uint32_t count = 0;
        if (!q.empty() && rd32(g_barMenus + 0x510, &count)) HLOG("browser search: %u entries listed", count);
        return;
    }
    if (q.text == mapSearchShown(g_barMenus)) return;
    g_mapBarQuery = q;
    g_mapBarSet = true;
    g_mapGameAtBar = gameMapText(g_barMenus); // the game's own text stays; the bar's search wins until it changes
    hostSetSettingInt("BrowserSearchUsed", 1);
    HLOG("browser search: track list: \"%s\" (%zu words, bar)", narrow(q.text).c_str(), q.words.size());
    redrawMaps(g_barMenus);
    uint32_t count = 0;
    if (rd32(g_barMenus + kMenusMapCount, &count)) HLOG("browser search: %u tracks listed", count);
}

// Game thread, every frame: whether the bar shows, its place, the pause after typing, the order buttons.
void barStep(const Screen& sc, Kind shown, bool allowed) {
    g_barVisible = false;
    if (shown == Kind::None || !allowed || !g_getLocation || (shown == Kind::Maps && !g_mapRedraw) || !placeBar(sc)) return;
    if (shown != g_barKind) {
        // the other list: its own search in the field
        g_barKind = shown;
        g_barTextInit = false;
        g_barPending = false;
        g_barOrderReq = -1;
    }
    g_barVisible = true;
    g_barMenus = sc.menus;
    const std::wstring now = shown == Kind::Replays ? g_replayQuery.text : mapSearchShown(sc.menus);
    if (!g_barTextInit || (!g_barPending && now != g_barSeen)) {
        // the start, or the game's dialog changed the search: the bar shows it
        const std::string t = narrow(now);
        strncpy_s(g_barText, t.c_str(), _TRUNCATE);
        g_barSeen = now;
        g_barTextInit = true;
    }
    if (g_barOrderReq >= 0) {
        const int o = g_barOrderReq;
        g_barOrderReq = -1;
        const bool replays = shown == Kind::Replays;
        if (o != static_cast<int>(InterlockedCompareExchange(replays ? &g_orderReplays : &g_orderMaps, 0, 0))) browserSearchSetOrder(replays, o == 1);
    }
    if (g_barPending && (g_barApplyNow || GetTickCount() - g_barChangedAt >= 350)) applyBar();
}

} // namespace

// ImGui frame (overlay.cpp): the bar over the title, when barStep placed it this frame.
bool browserSearchDrawBar() {
    g_barHovered = false;
    if (!g_barVisible) return false;
    ImGuiIO& io = ImGui::GetIO();
    const BarLayout L = barLayout(g_barIn, io.DisplaySize.x, io.DisplaySize.y);
    if (!L.ok) return false;
    const bool replays = g_barKind == Kind::Replays;
    const bool newest = InterlockedCompareExchange(replays ? &g_orderReplays : &g_orderMaps, 0, 0) == static_cast<LONG>(Order::Newest);
    const PixRect& f = L.field;
    const float right = L.buttons == 2 ? L.btnX[1] + L.btnRx * 1.15f : f.r + 2.0f;
    ImFont* gf = gameListFont();
    ImFont* body = ui::fonts().body, *bold = ui::fonts().bodyBold;
    if (bsdraw::beginTight("##hz-browser-search", f.l - 2.0f, L.title.t, right, L.title.b)) {
        const bsdraw::FieldResult r = bsdraw::drawField(f, g_barText, sizeof(g_barText), g_barFocusReq, gf, body);
        g_barFocusReq = false;
        if (r.changed) {
            g_barPending = true;
            g_barChangedAt = GetTickCount();
        }
        // Enter and Esc belong to the field: the game would open the selected entry or go back
        if (r.enter) dinputHoldUntilReleased(VK_RETURN);
        if (r.escape) dinputHoldUntilReleased(VK_ESCAPE);
        if (r.now) {
            g_barPending = true;
            g_barApplyNow = true;
        }
        if (L.buttons == 2) {
            if (bsdraw::roundButton("##byname", ImVec2(L.btnX[0], L.btnY), L.btnRx, L.btnR, !newest, 0, "By name", gf, bold)) g_barOrderReq = 0;
            if (bsdraw::roundButton("##newest", ImVec2(L.btnX[1], L.btnY), L.btnRx, L.btnR, newest, 1, "Newest first", gf, bold)) g_barOrderReq = 1;
        }
        g_barHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        ImGui::End();
    }
    if (L.buttons == 1) {
        const float r = L.btnR, rx = L.btnRx, pad = r * 0.2f;
        if (bsdraw::beginTight("##hz-browser-order", L.btnX[0] - rx - pad, L.btnY - r - pad, L.btnX[0] + rx + pad, L.btnY + r + pad)) {
            // one switch: shows the order in use, a click takes the other one
            if (bsdraw::roundButton("##order", ImVec2(L.btnX[0], L.btnY), rx, r, false, newest ? 1 : 0,
                                    newest ? "Newest first. Click: by name." : "By name. Click: newest first.", gf, bold))
                g_barOrderReq = newest ? 0 : 1;
            g_barHovered = g_barHovered || ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
            ImGui::End();
        }
    }
    return true;
}

bool browserSearchBarWanted() { return g_barVisible; }
bool browserSearchBarHovered() { return g_barHovered; }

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
    if (!slash) return;
    // with the bar on screen the key is the bar's: the game's own '/' on the track list would open its dialog
    if (g_barVisible) dinputHoldUntilReleased(static_cast<int>(w));
    InterlockedExchange(&g_slash, 1);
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
    if (shown != Kind::None) logLayout(sc);
    if (shown == Kind::Replays) samplePicker();
    // the screen check above is the real one (the main menu shows the list, nothing in front); the game state only
    // rules out a race, an editor and a replay (it says Loading while the last map is still set)
    const HorizonGameState gs = game().gameState();
    const bool inRun = gs == HORIZON_STATE_SOLO_RACE || gs == HORIZON_STATE_NET_RACE || gs == HORIZON_STATE_END_RACE ||
                       gs == HORIZON_STATE_EDITOR || gs == HORIZON_STATE_REPLAY;
    const bool allowed = !menuOpen() && !layoutModeOn() && !game().isOnline() && !inRun;
    barStep(sc, shown, allowed && !g_dialogOpen);
    if (shown != Kind::None && shown != g_lastKind) screenEntered(shown, sc);
    if (sc.mainShown && !sc.dialog) g_lastKind = sc.kind;
    else if (!sc.mainShown) g_lastKind = Kind::None;
    if (g_dialogOpen) {
        dialogStep();
        return;
    }
    if (g_mapSlashWait > 0) {
        if (shown != Kind::Maps || gameDialogPending() || !allowed) g_mapSlashWait = 0; // the game took it, or gone
        else if (--g_mapSlashWait == 0) mapSearchFallback(sc);
    }
    if (!slash || !allowed || gameDialogPending()) return;
    if (g_barVisible) g_barFocusReq = true; // the bar takes the text; the dialogs only when there is no bar
    else if (shown == Kind::Replays) openReplayDialog(sc);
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
        const bool read = app && readScreen(g_mem, reinterpret_cast<uintptr_t>(app), g_nameTable, &sc) && !sc.dialog;
        const bool replays = read && sc.kind == Kind::Replays && !g_replayQuery.empty();
        const bool maps = read && sc.kind == Kind::Maps && g_mapBarSet && !g_mapBarQuery.empty() && g_mapRedraw;
        uninstall("switched off");
        g_status = "off";
        if (replays && !cpLoaded()) redrawReplays(sc.menus);
        if (maps && !cpLoaded()) redrawMaps(sc.menus);
    } else if (on && !g_installed && !g_gaveUp) {
        g_status = "starting";
    }
}

void browserSearchSetOrder(bool replays, bool newest) {
    const Order o = newest ? Order::Newest : Order::Name;
    hostSetSettingInt(replays ? "BrowserOrderReplays" : "BrowserOrderMaps", static_cast<int>(o));
    InterlockedExchange(replays ? &g_orderReplays : &g_orderMaps, static_cast<LONG>(o));
    HLOG("menu: %s %s", replays ? "replays" : "tracks", orderText(o));
    if (!g_installed) return;
    void* app = gamectl::appObject();
    Screen sc;
    if (!app || !readScreen(g_mem, reinterpret_cast<uintptr_t>(app), g_nameTable, &sc) || sc.dialog || !sc.mainShown) return;
    if (replays && sc.kind == Kind::Replays) redrawReplays(sc.menus);
    else if (!replays && sc.kind == Kind::Maps && g_mapRedraw) redrawMaps(sc.menus); // the list is built again, sorted
}

int browserSearchOrder(bool replays) { return hostSettingInt(replays ? "BrowserOrderReplays" : "BrowserOrderMaps", 0) == 1 ? 1 : 0; }

int browserSearchSetting() { return onFromSetting(hostSettingInt("BrowserSearch", kSettingDefault)) ? 1 : 0; }

std::string browserSearchStatus() {
    if (!g_installed) return g_status;
    char buf[200];
    snprintf(buf, sizeof(buf), "on; replay search \"%s\"", narrow(g_replayQuery.text).c_str());
    return buf;
}

} // namespace horizon

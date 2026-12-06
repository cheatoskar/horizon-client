// Track and replay header index for TMNF/TMUF ("Fast track lists", host setting TrackIndex; on by default since 0.4.2).
//
// What the game does (TMNF 2.11.26 = TMLoader 2.12.0 code, TmForever.map names, static analysis 2026-12-06):
// - Every header the game needs from a file goes through CSystemFid::LoadHeaderUserData (0x4260b0): it frees the
//   fid's header block (+0x68), opens the file, reads the GBX header (DoFidLoadRefs, archive mode 1 = header only) and
//   sets the class id (+0x64) and the header block (+0x68). That open is what costs 15-40 ms a file here (my folder:
//   18 897 files, opening each and reading 64 bytes took 260 s cold).
// - Reload of the replay list (CGameCtnMenus::MenuReplay_OnRefresh -> ScanDiskForReplays ->
//   CGameCtnReplayRecordInfo::RefreshFromDisk 0x659190) and of the track list (ScanDiskForChallenges ->
//   CGameCtnChallengeInfo::RefreshFromDisk 0x5cf100): drop infos whose file is gone, list every file of the class under
//   the folders (recursive), and Build an info per file. Build on a file that has an info already calls
//   ResetHeaderUserDatas and then SetFid, which reads the header again: EVERY file is opened on every Reload.
// - Start (CGameCtnApp::LoadAndRefreshFidCache -> CPlugFileFidCache::InstallAndUpdate 0x89a360): the game's own
//   cache (Config\User.FidCache.Gbx) keeps header blocks per FOLDER. A folder whose write time changed (a replay added
//   or removed, e.g. in Autosaves) is "dirty", and every file in it is read again with LoadHeaderUserData.
// - The game's own cache restores exactly two fields per file: +0x64 (CPlugFileFidCache::AssociateFidWithThis) and
//   +0x68 (CSystemFid::HeaderUserData_RestoreFromCache 0x426200, a copy of the block). That is how most files get
//   their header at a normal start, so a fid with only these two fields set is a state the game knows.
//
// What this does: one inline hook on LoadHeaderUserData. For a .Gbx under <user folder>\Tracks\ whose size and last
// write time are those of a block the game read before (the index, trackindex_core.h), it does what the game's cache
// does (free the old block, +0x64 = class id, RestoreFromCache with the game's own bytes) and skips the file read.
// Anything else (new or changed file, a file elsewhere, a pack, a buffer argument, any doubt) runs the game's own
// function, and its result is stored for the next time. The game's per-file code (Build, SetFid, the lists, sorting,
// removing infos of deleted files) is untouched. Three more hooks only time the refreshes for the log.
//
// Never: with Competition Patch loaded (not installed; removed again if it shows up later), on another exe build
// (every hooked and called function is checked byte for byte first), or anything written under Documents\TrackMania
// (only file sizes and times are read there). The index lives in <data>\track-index\headers.bin.
//
// Modes (host.json "TrackIndex", missing = 1, see tindex::modeFromSetting): 0 off (nothing hooked), 1 on, 2 measure
// only (the same hooks, but every read goes to the game and nothing is stored: the log shows the game's own times for
// comparison).
#include "host/host.h"

#include <cstdio>
#include <string>

#include "common/util.h"
#include "host/game/trackindex_core.h"
#include "host/game/trackindex_sites.h"

namespace horizon {
namespace {

using namespace tindex;

using LoadHdrFn = void(__thiscall*)(void* fid, void* buffer);
using RestoreFn = void(__thiscall*)(void* fid, const void* data, uint32_t size);
using FreeFn = void(__cdecl*)(void* p);
using ReplayRefreshFn = void(__cdecl*)(void* folders);
using ChallengeRefreshFn = void(__cdecl*)(void* folders, void* callback);
using FidCacheFn = int(__cdecl*)(void* refBuffer, void* folders, int flag);

int g_mode = 0;               // 0 off, 1 on, 2 measure only (set once at install)
volatile LONG g_active = 0;   // hooks in place and wanted; 0 after Competition Patch showed up: everything passes
uintptr_t g_delta = 0;
LoadHdrFn g_origLoad = nullptr;
ReplayRefreshFn g_origReplay = nullptr;
ChallengeRefreshFn g_origChallenge = nullptr;
FidCacheFn g_origFidCache = nullptr;
RestoreFn g_restore = nullptr;
FreeFn g_free = nullptr;
uintptr_t g_diskLoader = 0;
FidLayout g_layout;
std::wstring g_folderLower; // <user folder>\tracks\ in lower case
std::string g_status = "off";

Store g_store;
HANDLE g_storeReady = nullptr; // set when the background open finished (ok or not)
bool g_storeOk = false;
std::string g_storeLog;
std::wstring g_storeFile;

// counters (game thread almost always; Interlocked for the odd other caller)
struct Counters {
    volatile LONG asked = 0;      // LoadHeaderUserData calls without a buffer argument
    volatile LONG served = 0;     // from the index, no file read
    volatile LONG stored = 0;     // read by the game, new or changed, stored
    volatile LONG readKept = 0;   // read by the game, not stored (changed while read, brand new, failed, too big)
    volatile LONG notIndexed = 0; // not a .Gbx under Tracks\, a pack, no path, no stat: the game's read
    volatile LONG changed = 0;    // known path with another size or time (part of stored/readKept)
};
Counters g_c;
thread_local int t_depth = 0;

// ------------------------------------------------------------------ guarded memory access

bool rd32(uintptr_t addr, uint32_t* out) {
    __try {
        *out = *reinterpret_cast<const uint32_t*>(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool wr32(uintptr_t addr, uint32_t v) {
    __try {
        *reinterpret_cast<uint32_t*>(addr) = v;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool copyBytes(void* dst, uintptr_t src, size_t n) {
    __try {
        memcpy(dst, reinterpret_cast<const void*>(src), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

class GameMem final : public Mem {
public:
    bool read32(uintptr_t addr, uint32_t* out) override { return addr > 0x10000 && rd32(addr, out); }
    bool readWide(uintptr_t addr, uint32_t len, wchar_t* out) override {
        return addr > 0x10000 && len <= 1024 && copyBytes(out, addr, len * sizeof(wchar_t));
    }
};

// ------------------------------------------------------------------ the header read

// The index file is read on a thread at host start; until then (and when it could not be opened) every read is the game's.
bool storeReady() { return g_storeReady && WaitForSingleObject(g_storeReady, 0) == WAIT_OBJECT_0 && g_storeOk; }

struct Plan {
    bool store = false;
    std::wstring path;
    Stat before;
    bool changed = false;
};

// Before the game's read. True: served from the index (the game's function is not called).
bool beforeRead(void* fid, Plan* p) {
    const uintptr_t f = reinterpret_cast<uintptr_t>(fid);
    uint32_t loader = 0;
    GameMem mem;
    std::wstring path;
    if (!rd32(f + kFidLoader, &loader) || loader != g_diskLoader || !fidPath(mem, g_layout, f, &path) ||
        !indexable(lowerPath(path), g_folderLower)) {
        InterlockedIncrement(&g_c.notIndexed);
        return false;
    }
    if (g_mode != 1 || !storeReady()) {
        InterlockedIncrement(&g_c.notIndexed);
        return false;
    }
    Stat st;
    const bool statOk = statPath(path.c_str(), &st);
    uint32_t classId = 0;
    std::string data;
    bool noData = false;
    const Store::Look look = statOk ? g_store.lookup(path, st, &classId, &data, &noData) : Store::Look::Miss;
    switch (decide(true, statOk, look, noData)) {
    case Decide::PassNotIndexed: InterlockedIncrement(&g_c.notIndexed); return false;
    case Decide::ReadAndStore:
        p->store = true;
        p->path = path;
        p->before = st;
        p->changed = look == Store::Look::Changed;
        return false;
    case Decide::Serve: break;
    }
    // what LoadHeaderUserData does before its read, then what the game's cache does for a cached file
    uint32_t old = 0;
    if (!rd32(f + kFidHeader, &old)) return false;
    if (old > 1) g_free(reinterpret_cast<void*>(old));
    wr32(f + kFidHeader, 0);
    wr32(f + kFidClassId, classId);
    g_restore(fid, data.data(), static_cast<uint32_t>(data.size())); // never a "no data" record (decide)
    InterlockedIncrement(&g_c.served);
    return true;
}

// After the game's read: keep its result for the next time.
void afterRead(void* fid, const Plan& p) {
    const uintptr_t f = reinterpret_cast<uintptr_t>(fid);
    if (p.changed) InterlockedIncrement(&g_c.changed);
    uint32_t classId = 0, block = 0;
    Stat after;
    const bool afterOk = statPath(p.path.c_str(), &after);
    // a block of 1 ("no header user data") is not stored: a read that failed once can leave it too (storableBlock)
    if (!rd32(f + kFidClassId, &classId) || !rd32(f + kFidHeader, &block) || !storableBlock(block) ||
        !storable(p.before, afterOk, after, nowFiletime(), classId)) {
        InterlockedIncrement(&g_c.readKept);
        return;
    }
    uint8_t head[4 + 8 * kMaxChunks];
    uint32_t count = 0;
    if (!rd32(block, &count) || count == 0 || count > kMaxChunks || !copyBytes(head, block, 4 + 8 * count)) {
        InterlockedIncrement(&g_c.readKept);
        return;
    }
    const uint32_t size = blockSize(head, 4 + 8 * count);
    std::string bytes(size, '\0');
    if (!size || !copyBytes(&bytes[0], block, size) || !g_store.put(p.path, p.before, classId, reinterpret_cast<const uint8_t*>(bytes.data()), size)) {
        InterlockedIncrement(&g_c.readKept);
        return;
    }
    InterlockedIncrement(&g_c.stored);
}

struct DepthGuard {
    DepthGuard() { ++t_depth; }
    ~DepthGuard() { --t_depth; }
};

void __fastcall detLoadHeader(void* fid, void* /*edx*/, void* buffer) {
    if (!g_active || buffer || t_depth > 0) {
        g_origLoad(fid, buffer);
        return;
    }
    DepthGuard depth;
    InterlockedIncrement(&g_c.asked);
    // While the index file is still being read (host start, background thread), every read is the game's own
    // (storeReady() in beforeRead): the game thread never waits for it.
    Plan plan;
    bool served = false;
    try {
        served = beforeRead(fid, &plan);
    } catch (...) {
        served = false;
        plan.store = false;
    }
    if (served) return;
    g_origLoad(fid, buffer);
    if (plan.store) {
        try {
            afterRead(fid, plan);
        } catch (...) {
        }
    }
}

// ------------------------------------------------------------------ timing of the refreshes

struct Snap {
    LONG asked, served, stored, readKept, notIndexed, changed;
    LARGE_INTEGER t;
};
Snap snap() {
    Snap s;
    s.asked = g_c.asked;
    s.served = g_c.served;
    s.stored = g_c.stored;
    s.readKept = g_c.readKept;
    s.notIndexed = g_c.notIndexed;
    s.changed = g_c.changed;
    QueryPerformanceCounter(&s.t);
    return s;
}

void logScope(const char* what, const Snap& a) {
    const Snap b = snap();
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    const double ms = 1000.0 * static_cast<double>(b.t.QuadPart - a.t.QuadPart) / static_cast<double>(f.QuadPart);
    const LONG asked = b.asked - a.asked, served = b.served - a.served, stored = b.stored - a.stored, kept = b.readKept - a.readKept,
               other = b.notIndexed - a.notIndexed, changed = b.changed - a.changed;
    if (g_mode == 2)
        HLOG("index (measure only): %s %.0f ms: %ld header reads, all by the game", what, ms, asked);
    else
        HLOG("index: %s %.0f ms: %ld header reads asked, %ld from the index (no file opened), %ld read by the game "
             "(%ld new or changed and stored, %ld not stored; %ld of them changed), %ld outside the index (other folder, pack, no file)",
             what, ms, asked, served, stored + kept, stored, kept, changed, other);
}

void __cdecl detReplayRefresh(void* folders) {
    if (!g_active) return g_origReplay(folders);
    const Snap a = snap();
    g_origReplay(folders);
    logScope("replay list (RefreshFromDisk)", a);
}

void __cdecl detChallengeRefresh(void* folders, void* callback) {
    if (!g_active) return g_origChallenge(folders, callback);
    const Snap a = snap();
    g_origChallenge(folders, callback);
    logScope("track list (RefreshFromDisk)", a);
}

int __cdecl detFidCache(void* refBuffer, void* folders, int flag) {
    if (!g_active) return g_origFidCache(refBuffer, folders, flag);
    const Snap a = snap();
    const int r = g_origFidCache(refBuffer, folders, flag);
    logScope("game file cache refresh (start, dirty folders)", a);
    return r;
}

// ------------------------------------------------------------------ hooks

struct Hook {
    SiteId site;
    void* detour;
    void** orig;
    uint8_t saved[kHookLen];
    bool in;
};
Hook g_hooks[] = {
    {kLoadHeaderUserData, reinterpret_cast<void*>(&detLoadHeader), reinterpret_cast<void**>(&g_origLoad), {}, false},
    {kReplayRefresh, reinterpret_cast<void*>(&detReplayRefresh), reinterpret_cast<void**>(&g_origReplay), {}, false},
    {kChallengeRefresh, reinterpret_cast<void*>(&detChallengeRefresh), reinterpret_cast<void**>(&g_origChallenge), {}, false},
    {kFidCacheUpdate, reinterpret_cast<void*>(&detFidCache), reinterpret_cast<void**>(&g_origFidCache), {}, false},
};

uintptr_t at(uintptr_t link) { return link + g_delta; }

bool checkSites(std::string* why) {
    const Site* s = sites();
    for (int i = 0; i < kSiteCount; i++) {
        uint8_t mem[56];
        if (!copyBytes(mem, at(s[i].link), s[i].len) || !siteMatches(s[i], mem, g_delta)) {
            char buf[160];
            snprintf(buf, sizeof(buf), "%s at %08X is not the known code (%s)", s[i].name, static_cast<unsigned>(s[i].link),
                     mem[0] == 0xe9 ? "another mod hooked it" : "another exe build");
            *why = buf;
            return false;
        }
    }
    return true;
}

bool patch(uintptr_t target, const uint8_t* bytes, size_t n) {
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(target), n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(reinterpret_cast<void*>(target), bytes, n);
    VirtualProtect(reinterpret_cast<void*>(target), n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(target), n);
    return true;
}

bool installHooks(std::string* why) {
    uint8_t* tramps = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tramps) {
        *why = "no memory for the trampolines";
        return false;
    }
    // trampolines first (the 7 moved bytes, then a jump back), so a detour can run as soon as its jump is written
    int i = 0;
    for (Hook& h : g_hooks) {
        const uintptr_t target = at(sites()[h.site].link);
        uint8_t* t = tramps + 32 * i++;
        memcpy(h.saved, reinterpret_cast<const void*>(target), kHookLen);
        memcpy(t, h.saved, kHookLen);
        t[kHookLen] = 0xe9;
        const int32_t back = static_cast<int32_t>((target + kHookLen) - (reinterpret_cast<uintptr_t>(t) + kHookLen + 5));
        memcpy(t + kHookLen + 1, &back, 4);
        *h.orig = t;
    }
    FlushInstructionCache(GetCurrentProcess(), tramps, 4096);
    DWORD old = 0;
    VirtualProtect(tramps, 4096, PAGE_EXECUTE_READ, &old);
    for (Hook& h : g_hooks) {
        const uintptr_t target = at(sites()[h.site].link);
        uint8_t jmp[kHookLen];
        jmp[0] = 0xe9;
        const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(h.detour) - (target + 5));
        memcpy(jmp + 1, &rel, 4);
        for (size_t k = 5; k < kHookLen; k++) jmp[k] = 0x90;
        if (!patch(target, jmp, kHookLen)) {
            *why = std::string("cannot write the code of ") + sites()[h.site].name;
            return false; // the ones in place keep working (each detour passes through when g_active is 0)
        }
        h.in = true;
    }
    return true;
}

// Puts the original bytes back where our jump still is (another mod may have hooked over it: then it stays, and our
// detour only passes the call on).
void removeHooks() {
    for (Hook& h : g_hooks) {
        if (!h.in) continue;
        const uintptr_t target = at(sites()[h.site].link);
        uint8_t now[5];
        if (!copyBytes(now, target, 5) || now[0] != 0xe9) continue;
        int32_t rel;
        memcpy(&rel, now + 1, 4);
        if (target + 5 + rel != reinterpret_cast<uintptr_t>(h.detour)) continue;
        if (patch(target, h.saved, kHookLen)) h.in = false;
    }
}

bool cpLoaded() { return state().competitionPatch || GetModuleHandleW(L"TMCompPatch.dll") != nullptr; }

bool fileExists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

DWORD WINAPI openStoreThread(LPVOID) {
    std::string log;
    // files deleted or moved since the last start are dropped here (and left out when the file is rewritten)
    g_storeOk = g_store.open(g_storeFile, 0x4d431494u /* TMNF 2.11.26 code */, &log, &fileExists);
    g_storeLog = log;
    SetEvent(g_storeReady);
    return 0;
}

bool g_started = false;   // trackIndexStart ran
bool g_installed = false; // hooks in
bool g_gaveUp = false;
DWORD g_lastCpCheck = 0;

} // namespace

// Host start (Forever adapter install): reads the setting and starts reading the index file in the background.
// Nothing is hooked here; that waits for the first frame, when Competition Patch is known.
void trackIndexStart() {
    if (g_started) return;
    g_started = true;
    const HostState& s = state();
    if (!(s.game.game & HORIZON_GAME_FOREVER)) return;
    g_mode = modeForStart(trackIndexSetting(), s.safeMode);
    if (s.safeMode) {
        g_status = "off: safe mode";
        HLOG("index: safe mode (Shift at the start): fast track lists off, nothing hooked");
        return;
    }
    if (g_mode == 0) {
        g_status = "off";
        HLOG("index: fast track lists off (host.json TrackIndex=0): nothing hooked");
        return;
    }
    std::wstring user = wide(s.infoUserFolder);
    if (user.empty()) user = s.game.exeFolder; // /useexedir: the game keeps Tracks\ next to the exe
    if (user.empty()) {
        g_mode = 0;
        g_status = "off: user folder unknown";
        HWARN("index: user folder unknown: off");
        return;
    }
    if (user.back() != L'\\') user += L'\\';
    g_folderLower = lowerPath(user + L"Tracks\\");
    if (g_mode == 1) {
        const std::wstring dir = s.dataRoot + L"data\\track-index\\";
        ensureDir(dir);
        g_storeFile = dir + L"headers.bin";
        g_storeReady = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE t = g_storeReady ? CreateThread(nullptr, 0, &openStoreThread, nullptr, 0, nullptr) : nullptr;
        if (t) CloseHandle(t);
        else if (g_storeReady) SetEvent(g_storeReady);
    }
}

// Every frame on the game thread (Forever adapter). First frame: hooks in (unless Competition Patch). Later: out again
// if Competition Patch shows up.
void trackIndexFrame() {
    if (!g_mode || g_gaveUp) return;
    if (!g_installed) {
        g_gaveUp = true; // one try per start
        if (cpLoaded()) {
            g_status = "off: Competition Patch";
            HLOG("index: Competition Patch is loaded: fast track lists stay off, nothing hooked");
            return;
        }
        g_delta = state().game.base - 0x00400000;
        std::string why;
        if (!checkSites(&why)) {
            g_status = "off: " + why;
            HWARN("index: %s: fast track lists stay off, nothing hooked", why.c_str());
            return;
        }
        g_restore = reinterpret_cast<RestoreFn>(at(sites()[kRestoreFromCache].link));
        g_free = reinterpret_cast<FreeFn>(at(sites()[kGameFree].link));
        g_diskLoader = at(kDiskLoader);
        g_layout.vtFolder = at(kVtFidsFolder);
        g_layout.vtDrive = at(kVtFidsDrive);
        InterlockedExchange(&g_active, 1);
        if (!installHooks(&why)) {
            InterlockedExchange(&g_active, 0);
            removeHooks();
            g_status = "off: " + why;
            HERR("index: %s: off", why.c_str());
            return;
        }
        g_installed = true;
        g_gaveUp = false;
        g_lastCpCheck = GetTickCount();
        if (g_mode == 2) {
            g_status = "measure only";
            HLOG("index: measure only (TrackIndex=2): LoadHeaderUserData and the list refreshes are timed, every read is the game's");
        } else {
            g_status = "on";
            HLOG("index: fast track lists on for %s (header reads from the index when size and time match; the game reads new and "
                 "changed files itself)",
                 utf8(g_folderLower).c_str());
        }
        return;
    }
    // index file state, once it is read
    static bool storeLogged = false;
    if (g_mode == 1 && !storeLogged && g_storeReady && WaitForSingleObject(g_storeReady, 0) == WAIT_OBJECT_0) {
        storeLogged = true;
        if (g_storeOk)
            HLOG("index: %s: %zu files known, %.1f MB%s%s", utf8(g_storeFile).c_str(), g_store.count(), g_store.fileBytes() / 1048576.0,
                 g_storeLog.empty() ? "" : "; ", g_storeLog.c_str());
        else
            HWARN("index: %s: %s: every header is the game's read", utf8(g_storeFile).c_str(), g_storeLog.c_str());
    }
    static bool fullLogged = false;
    if (g_mode == 1 && !fullLogged && g_store.full()) {
        fullLogged = true;
        HWARN("index: %s reached its size limit (%.0f MB): new and changed files are read by the game and not stored; "
              "delete the file to start it again",
              utf8(g_storeFile).c_str(), g_store.fileBytes() / 1048576.0);
    }
    const DWORD now = GetTickCount();
    if (now - g_lastCpCheck >= 1000) {
        g_lastCpCheck = now;
        if (cpLoaded()) {
            InterlockedExchange(&g_active, 0);
            removeHooks();
            g_status = "off: Competition Patch";
            g_gaveUp = true;
            HLOG("index: Competition Patch showed up: hooks removed, fast track lists off for this start");
        }
    }
}

std::string trackIndexStatus() {
    if (!g_installed || g_mode == 0) return g_status;
    char buf[200];
    snprintf(buf, sizeof(buf), "%s; this start: %ld header reads, %ld from the index, %ld stored", g_status.c_str(), g_c.asked, g_c.served,
             g_c.stored);
    return buf;
}

int trackIndexMode() { return g_mode; }

int trackIndexSetting() { return modeFromSetting(hostSettingInt("TrackIndex", kSettingDefault)); }

} // namespace horizon

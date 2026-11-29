// See cpuprof.h.
#include "cpuprof.h"

#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>

#include "sysopts.h"

namespace perf {
namespace cpuprof {

// ------------------------------------------------------------------ analysis (pure)

int moduleIndex(const std::vector<ModuleInfo>& modules, uint32_t a) {
    for (size_t i = 0; i < modules.size(); i++)
        if (a >= modules[i].base && a - modules[i].base < modules[i].size) return static_cast<int>(i);
    return -1;
}

namespace {

struct Tally {
    std::map<int, ModuleShare> mods;
    std::map<uint32_t, Bucket> buckets;
    int samples = 0;
    void add(const Sample& s, const std::vector<ModuleInfo>& modules) {
        samples++;
        const int self = moduleIndex(modules, s.pc);
        ModuleShare& m = mods[self];
        m.module = self;
        m.self++;
        // inclusive: once per module that is anywhere on this sample's stack
        int seen[kCallers + 1];
        int nSeen = 0;
        seen[nSeen++] = self;
        m.inclusive++;
        for (int i = 0; i < kCallers && s.callers[i]; i++) {
            const int c = moduleIndex(modules, s.callers[i]);
            bool dup = false;
            for (int k = 0; k < nSeen; k++) dup = dup || seen[k] == c;
            if (dup) continue;
            seen[nSeen++] = c;
            ModuleShare& cm = mods[c];
            cm.module = c;
            cm.inclusive++;
        }
        const uint32_t start = s.pc & ~(kBucket - 1);
        Bucket& b = buckets[start];
        b.module = self;
        b.start = start;
        b.samples++;
    }
    std::vector<ModuleShare> sortedModules() const {
        std::vector<ModuleShare> v;
        for (const auto& e : mods) v.push_back(e.second);
        std::sort(v.begin(), v.end(), [](const ModuleShare& a, const ModuleShare& b) {
            return a.self != b.self ? a.self > b.self : a.inclusive > b.inclusive;
        });
        return v;
    }
    std::vector<Bucket> topBuckets(size_t n) const {
        std::vector<Bucket> v;
        for (const auto& e : buckets) v.push_back(e.second);
        std::sort(v.begin(), v.end(), [](const Bucket& a, const Bucket& b) { return a.samples != b.samples ? a.samples > b.samples : a.start < b.start; });
        if (v.size() > n) v.resize(n);
        return v;
    }
};

} // namespace

Analysis analyze(const std::vector<Sample>& samples, const std::vector<double>& frameEnds, const std::vector<ModuleInfo>& modules,
                 double spikeMs) {
    Analysis a;
    a.spikeMs = spikeMs;
    a.samples = static_cast<int>(samples.size());
    a.frames = frameEnds.size() > 1 ? static_cast<int>(frameEnds.size()) - 1 : 0;
    if (!samples.empty()) a.seconds = samples.back().t - samples.front().t;
    Tally all;
    std::map<size_t, Tally> spikeTally; // frame index (its end) -> tally
    for (const Sample& s : samples) {
        all.add(s, modules);
        // the frame this sample belongs to: the first end at or after it, with the end before it as its start
        const auto it = std::lower_bound(frameEnds.begin(), frameEnds.end(), s.t);
        if (it == frameEnds.begin() || it == frameEnds.end()) continue;
        const size_t i = static_cast<size_t>(it - frameEnds.begin());
        const double ms = (frameEnds[i] - frameEnds[i - 1]) * 1000.0;
        if (ms > spikeMs) spikeTally[i].add(s, modules);
    }
    a.modules = all.sortedModules();
    a.top = all.topBuckets(60);
    for (const auto& e : spikeTally) {
        Spike sp;
        sp.start = frameEnds[e.first - 1];
        sp.ms = (frameEnds[e.first] - frameEnds[e.first - 1]) * 1000.0;
        sp.samples = e.second.samples;
        sp.modules = e.second.sortedModules();
        sp.top = e.second.topBuckets(8);
        a.spikes.push_back(sp);
    }
    std::sort(a.spikes.begin(), a.spikes.end(), [](const Spike& x, const Spike& y) { return x.ms > y.ms; });
    if (a.spikes.size() > 20) a.spikes.resize(20);
    return a;
}

namespace {

std::string modName(const std::vector<ModuleInfo>& modules, int i) {
    return i >= 0 && i < static_cast<int>(modules.size()) ? modules[static_cast<size_t>(i)].name : std::string("(no module)");
}

std::string jsonText(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\', o += c;
        else if (static_cast<unsigned char>(c) < 0x20) o += ' ';
        else o += c;
    }
    return o + "\"";
}

std::string csvText(const std::string& s) {
    if (s.find_first_of(",\"\r\n") == std::string::npos) return s;
    std::string o = "\"";
    for (char c : s) o += c == '"' ? std::string("\"\"") : std::string(1, c);
    return o + "\"";
}

std::string pct(int n, int total) {
    char b[32];
    snprintf(b, sizeof(b), "%.1f", total > 0 ? 100.0 * n / total : 0.0);
    return b;
}

std::string hex(uint32_t v) {
    char b[16];
    snprintf(b, sizeof(b), "%08x", v);
    return b;
}

// base-relative offset, and for the exe its link address (what Ghidra and TmForever.map use)
std::string rvaOf(const std::vector<ModuleInfo>& modules, const Bucket& b) {
    if (b.module < 0) return hex(b.start);
    const ModuleInfo& m = modules[static_cast<size_t>(b.module)];
    return "+" + hex(b.start - m.base);
}

std::string modulesJson(const std::vector<ModuleShare>& v, const std::vector<ModuleInfo>& modules, int total) {
    std::string o = "[";
    for (size_t i = 0; i < v.size(); i++) {
        o += (i ? "," : "") + std::string("{\"module\":") + jsonText(modName(modules, v[i].module)) + ",\"self\":" + std::to_string(v[i].self) +
             ",\"self_pct\":" + pct(v[i].self, total) + ",\"inclusive\":" + std::to_string(v[i].inclusive) +
             ",\"inclusive_pct\":" + pct(v[i].inclusive, total) + "}";
    }
    return o + "]";
}

std::string bucketsJson(const std::vector<Bucket>& v, const std::vector<ModuleInfo>& modules, int total, const Namer& name) {
    std::string o = "[";
    for (size_t i = 0; i < v.size(); i++) {
        o += (i ? "," : "") + std::string("{\"module\":") + jsonText(modName(modules, v[i].module)) + ",\"offset\":" +
             jsonText(rvaOf(modules, v[i])) + ",\"name\":" + jsonText(name ? name(v[i].start) : std::string()) +
             ",\"samples\":" + std::to_string(v[i].samples) + ",\"pct\":" + pct(v[i].samples, total) + "}";
    }
    return o + "]";
}

} // namespace

std::string reportJson(const Analysis& a, const std::vector<ModuleInfo>& modules, const Namer& name) {
    char head[256];
    snprintf(head, sizeof(head), "{\"samples\":%d,\"frames\":%d,\"seconds\":%.1f,\"spike_ms\":%.0f,\"exe_timestamp\":\"%08x\",", a.samples, a.frames,
             a.seconds, a.spikeMs, a.exeTimestamp);
    std::string o = head;
    o += "\"modules\":" + modulesJson(a.modules, modules, a.samples) + ",";
    o += "\"top\":" + bucketsJson(a.top, modules, a.samples, name) + ",";
    o += "\"spikes\":[";
    for (size_t i = 0; i < a.spikes.size(); i++) {
        const Spike& s = a.spikes[i];
        char sh[160];
        snprintf(sh, sizeof(sh), "{\"at_s\":%.3f,\"ms\":%.1f,\"samples\":%d,", s.start, s.ms, s.samples);
        o += (i ? "," : "") + std::string(sh) + "\"modules\":" + modulesJson(s.modules, modules, s.samples) +
             ",\"top\":" + bucketsJson(s.top, modules, s.samples, name) + "}";
    }
    return o + "]}\n";
}

std::string reportCsv(const Analysis& a, const std::vector<ModuleInfo>& modules, const Namer& name) {
    std::string o = "kind,frame_ms,module,offset,name,samples,percent\r\n";
    for (const ModuleShare& m : a.modules)
        o += "module_self,," + csvText(modName(modules, m.module)) + ",,," + std::to_string(m.self) + "," + pct(m.self, a.samples) + "\r\n";
    for (const ModuleShare& m : a.modules)
        o += "module_inclusive,," + csvText(modName(modules, m.module)) + ",,," + std::to_string(m.inclusive) + "," + pct(m.inclusive, a.samples) + "\r\n";
    for (const Bucket& b : a.top)
        o += "code,," + csvText(modName(modules, b.module)) + "," + rvaOf(modules, b) + "," + csvText(name ? name(b.start) : std::string()) + "," +
             std::to_string(b.samples) + "," + pct(b.samples, a.samples) + "\r\n";
    for (const Spike& s : a.spikes) {
        char ms[32];
        snprintf(ms, sizeof(ms), "%.1f", s.ms);
        for (const ModuleShare& m : s.modules)
            o += "spike_module," + std::string(ms) + "," + csvText(modName(modules, m.module)) + ",,," + std::to_string(m.self) + "," +
                 pct(m.self, s.samples) + "\r\n";
        for (const Bucket& b : s.top)
            o += "spike_code," + std::string(ms) + "," + csvText(modName(modules, b.module)) + "," + rvaOf(modules, b) + "," +
                 csvText(name ? name(b.start) : std::string()) + "," + std::to_string(b.samples) + "," + pct(b.samples, s.samples) + "\r\n";
    }
    return o;
}

std::string samplesCsv(const std::vector<Sample>& samples, const std::vector<double>& frameEnds, const std::vector<ModuleInfo>& modules) {
    std::string o = "t_s,frame_ms,module,offset";
    for (int i = 1; i <= kCallers; i++) o += ",c" + std::to_string(i) + "_module,c" + std::to_string(i) + "_offset";
    o += "\r\n";
    const double t0 = samples.empty() ? 0.0 : samples.front().t;
    auto where = [&modules](uint32_t a, std::string& out) {
        const int m = a ? moduleIndex(modules, a) : -1;
        if (!a) out += ",,";
        else if (m < 0) out += ",(no module)," + hex(a);
        else out += "," + csvText(modules[static_cast<size_t>(m)].name) + "," + hex(a - modules[static_cast<size_t>(m)].base);
    };
    for (const Sample& s : samples) {
        double ms = 0;
        const auto it = std::lower_bound(frameEnds.begin(), frameEnds.end(), s.t);
        if (it != frameEnds.begin() && it != frameEnds.end()) ms = (*it - *(it - 1)) * 1000.0;
        char head[48];
        snprintf(head, sizeof(head), "%.4f,%.1f", s.t - t0, ms);
        std::string line = head;
        where(s.pc, line);
        for (int i = 0; i < kCallers; i++) where(s.callers[i], line);
        o += line + "\r\n";
    }
    return o;
}

std::string summaryLine(const Analysis& a, const std::vector<ModuleInfo>& modules) {
    std::string o;
    for (size_t i = 0; i < a.modules.size() && i < 3; i++)
        o += (i ? ", " : "") + modName(modules, a.modules[i].module) + " " + pct(a.modules[i].self, a.samples) + "%";
    return o;
}

// ------------------------------------------------------------------ live sampler

namespace {

constexpr size_t kStackCopy = 2048; // 2 KB of stack: a few frames below the driver

volatile LONG g_running = 0, g_stop = 0, g_ready = 0, g_busy = 0, g_duringReset = 0;
char g_kind[32] = "cpuprofile";
char g_error[96] = "";
HANDLE g_target = nullptr;          // the game thread, opened in start() (errors are known at once)
HANDLE g_thread = nullptr;
unsigned long g_tid = 0;
double g_seconds = 30, g_startT = 0;
std::vector<Sample> g_samples;      // reserved before the sampler starts: push_back never reallocates
std::vector<double> g_frames;       // frame ends, sized before the start; g_frameCount is the fill
volatile LONG g_frameCount = 0;
std::vector<ModuleInfo> g_modules;
uint32_t g_stackCopy[kStackCopy / 4];

double now() { return sys::secondsSinceProcessStart(); }

bool readBytes(uintptr_t a, void* out, size_t n) {
    __try {
        memcpy(out, reinterpret_cast<const void*>(a), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Is `ret` right after a CALL instruction? (the shapes MSVC emits; as the hang log)
bool afterCall(uintptr_t ret) {
    unsigned char b[8];
    if (ret < 8 || !readBytes(ret - 8, b, 8)) return false;
    const unsigned char* e = b + 8;
    if (e[-5] == 0xE8) return true;
    if (e[-6] == 0xFF && (e[-5] == 0x15 || (e[-5] & 0xF8) == 0x90)) return true;
    if (e[-2] == 0xFF && ((e[-1] & 0xF8) == 0xD0 || (e[-1] & 0xF8) == 0x10)) return true;
    if (e[-3] == 0xFF && (e[-2] & 0xF8) == 0x50) return true;
    if (e[-4] == 0xFF && e[-3] == 0x54) return true;
    if (e[-7] == 0xFF && e[-6] == 0x94) return true;
    return false;
}

bool copyStack(uintptr_t esp, size_t n) {
    __try {
        memcpy(g_stackCopy, reinterpret_cast<const void*>(esp), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uintptr_t stackBaseOf(HANDLE t) {
    using Fn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    auto q = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread"));
    struct {
        LONG exitStatus;
        PVOID teb;
        PVOID pid, tid;
        ULONG_PTR affinity;
        LONG priority, basePriority;
    } tbi = {};
    uintptr_t base = 0;
    if (q && q(t, 0, &tbi, sizeof(tbi), nullptr) >= 0 && tbi.teb) readBytes(reinterpret_cast<uintptr_t>(tbi.teb) + 4, &base, sizeof(base));
    return base;
}

DWORD WINAPI sampler(void*) {
    HANDLE t = g_target;
    const uintptr_t stackBase = stackBaseOf(t);
    // ~1 ms steps: a high-resolution waitable timer (Windows 10 1803+), else Sleep(1)
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); // sample on time; each step is a few microseconds
    const double end = g_startT + g_seconds;
    double modulesAt = now();
    while (!g_stop && now() < end) {
        // modules loaded meanwhile (the game start loads d3d9, the driver, mods): the list again once a second, while the
        // game thread runs (allocation is fine here)
        if (now() - modulesAt > 1.0) {
            modulesAt = now();
            std::vector<ModuleInfo> fresh = currentModules();
            for (const ModuleInfo& m : g_modules)
                if (moduleIndex(fresh, m.base) < 0) fresh.push_back(m); // unloaded since: kept for the samples it had
            g_modules.swap(fresh);
        }
        if (timer) {
            LARGE_INTEGER due;
            due.QuadPart = -10000; // 1 ms
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
            WaitForSingleObject(timer, 20);
        } else {
            Sleep(1);
        }
        if ((g_busy && !g_duringReset) || g_samples.size() >= g_samples.capacity()) continue;
        // ---- suspended: no allocation, no lock, no log
        if (SuspendThread(t) == static_cast<DWORD>(-1)) break;
        CONTEXT ctx = {};
        ctx.ContextFlags = CONTEXT_CONTROL;
        const bool ok = GetThreadContext(t, &ctx) != FALSE;
        size_t bytes = 0;
        if (ok) {
            size_t n = kStackCopy;
            if (stackBase > ctx.Esp && stackBase - ctx.Esp < n) n = (stackBase - ctx.Esp) & ~static_cast<size_t>(3);
            bytes = copyStack(ctx.Esp, n) ? n : 0;
        }
        ResumeThread(t);
        // ---- running again
        if (!ok) continue;
        Sample s;
        s.t = now();
        s.pc = ctx.Eip;
        int k = 0;
        for (size_t i = 0; i < bytes / 4 && k < kCallers; i++) {
            const uint32_t v = g_stackCopy[i];
            if (moduleIndex(g_modules, v) < 0 || (k && s.callers[k - 1] == v)) continue;
            if (afterCall(v)) s.callers[k++] = v;
        }
        g_samples.push_back(s);
    }
    if (timer) CloseHandle(timer);
    CloseHandle(t);
    g_target = nullptr;
    InterlockedExchange(&g_ready, 1);
    InterlockedExchange(&g_running, 0);
    return 0;
}

const char* nearestExport(const ModuleInfo& m, uint32_t a, uint32_t* off) {
    __try {
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(static_cast<uintptr_t>(m.base));
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(static_cast<uintptr_t>(m.base) + dos->e_lfanew);
        const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
        if (!dir.VirtualAddress) return nullptr;
        auto* ex = reinterpret_cast<IMAGE_EXPORT_DIRECTORY*>(static_cast<uintptr_t>(m.base) + dir.VirtualAddress);
        auto* names = reinterpret_cast<DWORD*>(static_cast<uintptr_t>(m.base) + ex->AddressOfNames);
        auto* ords = reinterpret_cast<WORD*>(static_cast<uintptr_t>(m.base) + ex->AddressOfNameOrdinals);
        auto* funcs = reinterpret_cast<DWORD*>(static_cast<uintptr_t>(m.base) + ex->AddressOfFunctions);
        const uint32_t rva = a - m.base;
        DWORD best = 0;
        const char* bestName = nullptr;
        for (DWORD i = 0; i < ex->NumberOfNames; i++) {
            const DWORD f = funcs[ords[i]];
            if (f <= rva && f > best) {
                best = f;
                bestName = reinterpret_cast<const char*>(static_cast<uintptr_t>(m.base) + names[i]);
            }
        }
        if (!bestName || rva - best > 0x20000) return nullptr;
        *off = rva - best;
        return bestName;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

} // namespace

std::vector<ModuleInfo> currentModules() {
    std::vector<ModuleInfo> v;
    HMODULE mods[1024];
    DWORD needed = 0;
    if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &needed)) return v;
    const DWORD n = needed / sizeof(HMODULE) < 1024 ? needed / sizeof(HMODULE) : 1024;
    HMODULE exe = GetModuleHandleW(nullptr);
    for (DWORD i = 0; i < n; i++) {
        MODULEINFO mi = {};
        if (!GetModuleInformation(GetCurrentProcess(), mods[i], &mi, sizeof(mi))) continue;
        ModuleInfo m;
        m.base = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mi.lpBaseOfDll));
        m.size = mi.SizeOfImage;
        m.exe = mods[i] == exe;
        char path[MAX_PATH] = "";
        GetModuleFileNameA(mods[i], path, MAX_PATH);
        const char* slash = strrchr(path, '\\');
        m.name = slash ? slash + 1 : path;
        v.push_back(m);
    }
    return v;
}

std::string nameOf(const std::vector<ModuleInfo>& modules, uint32_t a) {
    const int i = moduleIndex(modules, a);
    if (i < 0) return std::string();
    const ModuleInfo& m = modules[static_cast<size_t>(i)];
    char b[200];
    if (m.exe) {
        snprintf(b, sizeof(b), "VA %08x", a - m.base + 0x400000u); // the exe's link address (Ghidra, TmForever.map)
        return b;
    }
    uint32_t off = 0;
    if (const char* e = nearestExport(m, a, &off)) {
        snprintf(b, sizeof(b), "%s+0x%x", e, off);
        return b;
    }
    return std::string();
}

const char* kind() { return g_kind; }
const char* lastError() { return g_error; }

bool start(unsigned long tid, double seconds, const char* kindName, bool duringReset) {
    // The caller may be the game thread itself (the menu button, the plugin's Init): the sampler is its own thread.
    g_error[0] = 0;
    if (g_running) {
        strncpy_s(g_error, "already running", _TRUNCATE);
        return false;
    }
    if (!tid) {
        strncpy_s(g_error, "the game thread is not known yet", _TRUNCATE);
        return false;
    }
    if (g_thread) {
        WaitForSingleObject(g_thread, 2000);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    g_target = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!g_target) {
        snprintf(g_error, sizeof(g_error), "OpenThread(%lu) failed, error %lu", tid, GetLastError());
        return false;
    }
    g_tid = tid;
    g_seconds = seconds < 1 ? 1 : seconds > 120 ? 120 : seconds;
    strncpy_s(g_kind, kindName && *kindName ? kindName : "cpuprofile", _TRUNCATE);
    InterlockedExchange(&g_duringReset, duringReset ? 1 : 0);
    g_modules = currentModules();
    g_samples.clear();
    g_samples.reserve(static_cast<size_t>(g_seconds * 1200.0) + 64);
    g_frames.assign(static_cast<size_t>(g_seconds * 1000.0) + 64, 0.0);
    InterlockedExchange(&g_frameCount, 0);
    InterlockedExchange(&g_stop, 0);
    InterlockedExchange(&g_ready, 0);
    g_startT = now();
    InterlockedExchange(&g_running, 1);
    g_thread = CreateThread(nullptr, 0, sampler, nullptr, 0, nullptr);
    if (!g_thread) {
        snprintf(g_error, sizeof(g_error), "CreateThread failed, error %lu", GetLastError());
        CloseHandle(g_target);
        g_target = nullptr;
        InterlockedExchange(&g_running, 0);
        return false;
    }
    return true;
}

void stop() { InterlockedExchange(&g_stop, 1); }
bool running() { return g_running != 0; }
double elapsed() { return g_running ? now() - g_startT : 0.0; }
void setBusy(bool busy) { InterlockedExchange(&g_busy, busy ? 1 : 0); }

void frame() {
    if (!g_running) return;
    const LONG i = g_frameCount;
    if (i < static_cast<LONG>(g_frames.size())) {
        g_frames[static_cast<size_t>(i)] = now();
        InterlockedExchange(&g_frameCount, i + 1);
    }
}

bool take(std::vector<Sample>* samples, std::vector<double>* frameEnds, std::vector<ModuleInfo>* modules) {
    if (!g_ready || g_running) return false;
    InterlockedExchange(&g_ready, 0);
    if (g_thread) {
        WaitForSingleObject(g_thread, 2000);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    *samples = g_samples;
    frameEnds->assign(g_frames.begin(), g_frames.begin() + g_frameCount);
    *modules = g_modules;
    g_samples.clear();
    g_samples.shrink_to_fit();
    return true;
}

} // namespace cpuprof
} // namespace perf

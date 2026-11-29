// "Who uses the CPU": a sampling profiler of the game's main thread, for Horizon Performance.
//
// A background thread wakes about 1000 times a second, suspends the game thread for a few microseconds, copies its
// instruction pointer and the top 512 bytes of its stack into a buffer that exists already, resumes it, and only then
// looks for return addresses in the copy. Nothing between SuspendThread and ResumeThread allocates, logs or takes a
// lock (a suspended thread may hold the heap or loader lock). Nothing in the game is hooked or written, so it also runs
// with the Competition Patch. Off until the player starts a profile (30 s), then it ends by itself.
//
// The result: per module, the share of the main thread's samples that were in it (self) and that had it anywhere on
// the stack (inclusive), the top code ranges (256-byte buckets, with the nearest export name or the exe's link
// address for Ghidra) per module, and the same for the frames that took longer than 50 ms (spikes).
#pragma once

#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

namespace perf {
namespace cpuprof {

constexpr int kCallers = 8;           // return addresses kept per sample (to reach the game function under d3d9/driver)
constexpr uint32_t kBucket = 0x100;   // code range per "function" bucket

struct Sample {
    double t = 0;                     // seconds (any clock, the same as the frame ends)
    uint32_t pc = 0;
    uint32_t callers[kCallers] = {};  // 0: none
};

struct ModuleInfo {
    uint32_t base = 0, size = 0;
    std::string name;
    bool exe = false;                 // the game exe: link address = base-relative + 0x400000
};

struct Bucket {
    int module = -1;                  // index into the modules, -1: no module (generated code)
    uint32_t start = 0;               // address of the bucket
    int samples = 0;
};
struct ModuleShare {
    int module = -1;                  // -1: no module
    int self = 0, inclusive = 0;
};
struct Spike {
    double start = 0, ms = 0;         // frame start, length
    int samples = 0;
    std::vector<ModuleShare> modules; // sorted by self, largest first
    std::vector<Bucket> top;          // the top buckets of this frame
};
struct Analysis {
    int samples = 0, frames = 0;
    double seconds = 0, spikeMs = 50;
    uint32_t exeTimestamp = 0;        // the game exe's PE timestamp (TMNF 4d431494): for tools\cpu_profile_report.py
    std::vector<ModuleShare> modules; // sorted by self, largest first
    std::vector<Bucket> top;          // over all samples, largest first (at most 60)
    std::vector<Spike> spikes;        // frames longer than spikeMs, longest first (at most 20)
};

// Pure: samples and the times frames ended (sorted), the module list. Tested without a game.
Analysis analyze(const std::vector<Sample>& samples, const std::vector<double>& frameEnds, const std::vector<ModuleInfo>& modules,
                 double spikeMs);
int moduleIndex(const std::vector<ModuleInfo>& modules, uint32_t address);  // -1: none

// Names for a bucket address ("TmForever.exe VA 005c3a00", "ntdll.dll!NtWaitForSingleObject+0xc").
using Namer = std::function<std::string(uint32_t address)>;
std::string reportJson(const Analysis& a, const std::vector<ModuleInfo>& modules, const Namer& name);
std::string reportCsv(const Analysis& a, const std::vector<ModuleInfo>& modules, const Namer& name);
// Every sample, for tools\cpu_profile_report.py (function names from TmForever.map, TMUF through the TMNF names):
// t_s, frame_ms, then module and offset of the instruction pointer and of up to kCallers return addresses.
std::string samplesCsv(const std::vector<Sample>& samples, const std::vector<double>& frameEnds, const std::vector<ModuleInfo>& modules);
// A short line for the menu: the three biggest modules by self time.
std::string summaryLine(const Analysis& a, const std::vector<ModuleInfo>& modules);

// ---- live (the game) ----
// Starts the sampler on the game thread `tid` for `seconds`. false: already running, or the thread can't be opened.
// kind: the file name part ("cpuprofile", "startprofile", "resetprofile"). duringReset: keep sampling while a device
// Reset runs (the Reset profile; the others pause then).
bool start(unsigned long tid, double seconds, const char* kind = "cpuprofile", bool duringReset = false);
const char* kind();                            // of the running or last profile
// Why the last start() returned false ("OpenThread failed, error 5", "already running").
const char* lastError();
void stop();                                   // ends a profile early (its samples are kept)
bool running();
double elapsed();                              // seconds of the running profile
// Game thread, once a frame: records the frame's end.
void frame();
// A device Reset in progress: no samples meanwhile.
void setBusy(bool busy);
// The finished profile, once (then it is cleared). false: none ready.
bool take(std::vector<Sample>* samples, std::vector<double>* frameEnds, std::vector<ModuleInfo>* modules);
// The live module list and names for the report (exports of the module, the exe's link address).
std::vector<ModuleInfo> currentModules();
std::string nameOf(const std::vector<ModuleInfo>& modules, uint32_t address);

} // namespace cpuprof
} // namespace perf

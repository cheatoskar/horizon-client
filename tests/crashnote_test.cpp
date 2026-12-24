// crashnote.cpp without a game: an access violation, a bad_alloc with the address space really used up (32-bit,
// 2 GB), the low-memory warning. And the reason for summarizeLast: with less than 1 MB left in one piece a copy of
// 30 s of frames fails, the summary read in place does not.
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <new>
#include <vector>

#include "../plugins/performance/perf_core.h"
#include "host/crashnote.h"

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { g_failed++; printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)

static bool guarded(void (*fn)()) {
    __try {
        fn();
        return true;
    } __except (horizon::noteCrash(GetExceptionInformation())) {
        return false;
    }
}

static perf::FrameRing* g_ring;
static perf::Summary g_sum;
static void readNull() { *reinterpret_cast<volatile int*>(0x10) = 1; }
static void copyFrames() { g_sum = perf::summarize(g_ring->last(8192)); }
static void inPlace() { g_sum = perf::summarizeLast(*g_ring, 8192); }

int main() {
    char note[512], mem[96];
    horizon::takeCrashNote(note, sizeof(note));
    CHECK(note[0] == 0);

    CHECK(!guarded(&readNull));
    horizon::takeCrashNote(note, sizeof(note));
    printf("%s\n", note);
    CHECK(strstr(note, "0xc0000005 (writing 0x00000010) at crashnote_test.exe+0x"));
    horizon::takeCrashNote(note, sizeof(note));
    CHECK(note[0] == 0);

    perf::FrameRing ring(8192);
    g_ring = &ring;
    perf::FrameSample f;
    f.frameMs = 4;
    for (int i = 0; i < 8192; i++) ring.push(f);
    CHECK(guarded(&copyFrames) && g_sum.frames == 8192);
    CHECK(!horizon::memoryRunsLow());

    // reserve everything down to blocks of 1 MB; smaller holes stay
    std::vector<void*> held;
    held.reserve(8192);
    for (SIZE_T size = 256u << 20; size >= (1u << 20); size /= 2)
        while (void* p = VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS)) held.push_back(p);
    horizon::describeMemory(mem, sizeof(mem));
    printf("full: %s\n", mem);
    const bool low = horizon::memoryRunsLow(), again = horizon::memoryRunsLow();
    const bool copied = guarded(&copyFrames);
    horizon::takeCrashNote(note, sizeof(note));
    g_sum = perf::Summary{};
    const bool direct = guarded(&inPlace);
    for (void* p : held) VirtualFree(p, 0, MEM_RELEASE);

    printf("%s\n", note);
    CHECK(low && !again);
    CHECK(!copied);
    CHECK(strstr(note, "bad_alloc") && strstr(note, ": out of memory)"));
    CHECK(direct && g_sum.frames == 8192);
    printf(g_failed ? "%d FAILED\n" : "all good\n", g_failed);
    return g_failed ? 1 : 0;
}

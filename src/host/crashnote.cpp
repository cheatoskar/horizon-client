// See crashnote.h. No allocation in here: it runs when memory may be gone.
#include "host/crashnote.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace horizon {
namespace {

struct Note {
    bool set = false;
    DWORD code = 0;
    DWORD thread = 0;
    void* address = nullptr;
    ULONG_PTR access = 0, target = 0; // access violation: 0 read, 1 write, 8 execute; the address it touched
    char type[96] = "";               // C++ exception: the type's decorated name, e.g. .?AVbad_alloc@std@@
};
Note g_note;

constexpr DWORD kCppException = 0xE06D7363; // MSVC throw

// MSVC x86: ExceptionInformation[2] is the ThrowInfo; its catchable type array's first entry is the thrown type.
void readCppType(const EXCEPTION_RECORD* r, char* out, size_t outSize) {
    __try {
        if (r->NumberParameters < 3 || !r->ExceptionInformation[2]) return;
        const auto* throwInfo = reinterpret_cast<const uint32_t*>(r->ExceptionInformation[2]);
        const auto* types = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(throwInfo[3]));
        if (!types || !types[0]) return;
        const auto* first = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(types[1]));
        const char* name = reinterpret_cast<const char*>(static_cast<uintptr_t>(first[1])) + 8; // TypeDescriptor::name
        size_t i = 0;
        for (; i + 1 < outSize && name[i] >= 32 && name[i] < 127; i++) out[i] = name[i];
        out[i] = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out[0] = 0;
    }
}

} // namespace

int noteCrash(EXCEPTION_POINTERS* ep) {
    if (ep && ep->ExceptionRecord) {
        const EXCEPTION_RECORD* r = ep->ExceptionRecord;
        Note n;
        n.set = true;
        n.code = r->ExceptionCode;
        n.thread = GetCurrentThreadId();
        n.address = r->ExceptionAddress;
        if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2) {
            n.access = r->ExceptionInformation[0];
            n.target = r->ExceptionInformation[1];
        }
        if (r->ExceptionCode == kCppException) readCppType(r, n.type, sizeof(n.type));
        g_note = n;
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

void describeMemory(char* out, size_t outSize) {
    MEMORYSTATUSEX ms = {};
    ms.dwLength = sizeof(ms);
    GlobalMemoryStatusEx(&ms);
    size_t largest = 0;
    const char* p = nullptr;
    MEMORY_BASIC_INFORMATION mbi;
    while (VirtualQuery(p, &mbi, sizeof(mbi)) == sizeof(mbi)) {
        if (mbi.State == MEM_FREE && mbi.RegionSize > largest) largest = mbi.RegionSize;
        const char* next = static_cast<const char*>(mbi.BaseAddress) + mbi.RegionSize;
        if (next <= p) break; // the end of the address space
        p = next;
    }
    constexpr double kMB = 1024.0 * 1024.0;
    snprintf(out, outSize, "%.0f of %.0f MB used, largest free block %.1f MB",
             static_cast<double>(ms.ullTotalVirtual - ms.ullAvailVirtual) / kMB, static_cast<double>(ms.ullTotalVirtual) / kMB,
             static_cast<double>(largest) / kMB);
}

void takeCrashNote(char* out, size_t outSize) {
    if (!outSize) return;
    out[0] = 0;
    if (!g_note.set) return;
    const Note n = g_note;
    g_note = Note{};
    char where[MAX_PATH + 32] = "";
    HMODULE m = nullptr;
    char file[MAX_PATH] = "";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<const char*>(n.address), &m) &&
        GetModuleFileNameA(m, file, sizeof(file))) {
        const char* base = strrchr(file, '\\');
        snprintf(where, sizeof(where), "%s+0x%x", base ? base + 1 : file,
                 static_cast<unsigned>(reinterpret_cast<uintptr_t>(n.address) - reinterpret_cast<uintptr_t>(m)));
    } else {
        snprintf(where, sizeof(where), "0x%p", n.address);
    }
    char detail[160] = "";
    if (n.code == EXCEPTION_ACCESS_VIOLATION)
        snprintf(detail, sizeof(detail), " (%s 0x%08x)", n.access == 1 ? "writing" : n.access == 8 ? "running" : "reading", static_cast<unsigned>(n.target));
    else if (n.code == kCppException)
        snprintf(detail, sizeof(detail), " (C++ %s%s)", n.type[0] ? n.type : "exception", strstr(n.type, "bad_alloc") ? ": out of memory" : "");
    char mem[96];
    describeMemory(mem, sizeof(mem));
    snprintf(out, outSize, "exception 0x%08lx%s at %s, thread %lu; memory: %s", n.code, detail, where, n.thread, mem);
}

bool memoryRunsLow() {
    static bool s_said = false;
    if (s_said) return false;
    MEMORYSTATUSEX ms = {};
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms) || ms.ullAvailVirtual >= 200ull * 1024 * 1024) return false;
    s_said = true;
    return true;
}

} // namespace horizon

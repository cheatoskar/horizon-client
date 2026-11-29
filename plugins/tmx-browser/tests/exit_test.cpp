// Exit test: the game ends with ExitProcess, without the plugins' Shutdown. Nothing may wait then.
// 2026-11-27: the quit hung ~1 min in tmx-browser (WinHttpCloseHandle from tmx::Net's destructor at DLL detach,
// waiting in IPHLPAPI/NSI for WinHTTP threads that ExitProcess had already ended).
//
//   exit_test.exe [dll...]            runs the cases below as child processes; each must end < 1 s after ExitProcess
//   exit_test.exe net <tickfile>      child: exit_probe.dll (a global tmx::Net in a DLL) with an open WinHTTP
//                                     session after a finished request and a second request running
//   exit_test.exe dll <tickfile> <p>  child: loads a plugin DLL, then ExitProcess
// The child writes GetTickCount64() into <tickfile> just before ExitProcess; the parent measures from there.
#include <windows.h>

#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

namespace {

const long kLimitMs = 1000;

[[noreturn]] void exitNow(const char* tickFile) {
    FILE* f = fopen(tickFile, "w");
    if (f) {
        fprintf(f, "%llu", static_cast<unsigned long long>(GetTickCount64()));
        fclose(f);
    }
    ExitProcess(0);
}

int childNet(const char* tickFile) {
    char dll[MAX_PATH];
    GetModuleFileNameA(nullptr, dll, MAX_PATH);
    char* slash = strrchr(dll, '\\');
    if (!slash) return 3;
    strcpy(slash + 1, "exit_probe.dll");
    HMODULE m = LoadLibraryA(dll);
    if (!m) return 3;
    using StartFn = int(__cdecl*)(void);
    const StartFn start = reinterpret_cast<StartFn>(GetProcAddress(m, "ExitProbe_Start"));
    if (!start) return 3;
    printf("  net child: HTTP status %d\n", start());
    fflush(stdout);
    exitNow(tickFile);
}

int childDll(const char* tickFile, const char* path) {
    HMODULE m = LoadLibraryA(path);
    if (!m) return 3;
    Sleep(200);
    exitNow(tickFile);
}

// Runs a child; the ms from its ExitProcess call to its end, -1 when it failed, 30000 when it hung.
long runChild(const std::string& mode, const std::string& extra) {
    char self[MAX_PATH], tmp[MAX_PATH], tick[MAX_PATH];
    GetModuleFileNameA(nullptr, self, MAX_PATH);
    GetTempPathA(MAX_PATH, tmp);
    GetTempFileNameA(tmp, "hzx", 0, tick);
    DeleteFileA(tick);
    std::string cmd = std::string("\"") + self + "\" " + mode + " \"" + tick + "\"" + extra;
    STARTUPINFOA si = {sizeof(si)};
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessA(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return -1;
    const DWORD w = WaitForSingleObject(pi.hProcess, 60000);
    const ULONGLONG end = GetTickCount64();
    if (w != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 9);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    unsigned long long at = 0;
    FILE* f = fopen(tick, "r");
    if (f) {
        if (fscanf(f, "%llu", &at) != 1) at = 0;
        fclose(f);
    }
    DeleteFileA(tick);
    if (w != WAIT_OBJECT_0) return 30000;
    if (code != 0 || at == 0) return -1;
    return static_cast<long>(end - at);
}

} // namespace

int main(int argc, char** argv) {
    if (argc >= 3 && strcmp(argv[1], "net") == 0) return childNet(argv[2]);
    if (argc >= 4 && strcmp(argv[1], "dll") == 0) return childDll(argv[2], argv[3]);

    struct Case {
        std::string mode, extra, label;
    };
    std::vector<Case> cases = {{"net", "", "net (open WinHTTP session)"}};
    for (int i = 1; i < argc; i++) cases.push_back({"dll", std::string(" \"") + argv[i] + "\"", argv[i]});
    int failures = 0;
    for (const Case& c : cases) {
        const long ms = runChild(c.mode, c.extra);
        const bool ok = ms >= 0 && ms < kLimitMs;
        if (!ok) failures++;
        printf("%s exit %s: %ld ms\n", ok ? "ok  " : "FAIL", c.label.c_str(), ms);
    }
    printf("%zu checks, %d failures\n", cases.size(), failures);
    return failures ? 1 : 0;
}

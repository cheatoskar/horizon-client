// exit_probe.dll for exit_test.exe: a global tmx::Net inside a DLL like the plugin's g_net. The C runtime destroys
// a DLL's globals at DLL_PROCESS_DETACH, also during ExitProcess (an EXE's globals are not destroyed there).
#include <windows.h>

#include "tmx_net.h"

namespace {
tmx::Net g_net;
}

// Sends one request and waits for its answer (up to 10 s), then starts a second one that is still running when
// this returns. Returns the HTTP status of the first (0 no connection).
extern "C" __declspec(dllexport) int __cdecl ExitProbe_Start(void) {
    g_net.configure("TM-Horizon/exit-test", 0, 0);
    tmx::NetJob job;
    job.id = 1;
    job.lane = tmx::Lane::Api;
    job.url = "https://tmnf.exchange/api/maps?count=1&fields=MapId";
    job.maxBytes = 1 << 20;
    g_net.submit(job);
    tmx::NetResult r;
    for (int i = 0; i < 200 && !g_net.poll(r); i++) Sleep(50);
    job.id = 2;
    g_net.submit(job);
    Sleep(50);
    return r.r.status;
}

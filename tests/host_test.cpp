// Integration test without a game: loads the real loader/host DLLs in this process.
//
//   host_test loader <dir>        dir\dinput8.dll (Legacy Loader) + dir\dinput8.chain.dll (test chain) +
//                                 dir\horizon\host.dll: DirectInput8Create must work, go through the chain,
//                                 and the host must stay OFF (this exe is not a known game) and say so.
//   host_test host <dir> [safe] [expect-plugin|expect-no-plugin] [expect-abi12]
//                                 HorizonHostInit in test mode, then a D3D9 device on a hidden window, frames
//                                 with the menu open (HORIZON_TEST_MENU=1), a PNG of the frame into screens\.
//                                 widgets / widgets-anchored: the sample's Clock widget through a play session
//                                 (testWidgets below).
// Exit code 0 = all checks passed. The host log of the run is checked for the expected lines.
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <unknwn.h>
#include <d3d9.h>
#include <dinput.h>
#include <wincodec.h>

#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "horizon_plugin.h" // HORIZON_EVENT_* for the widgets run

static int g_failed = 0;
static void check(bool ok, const char* what) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_failed++;
}

static std::string readAll(const std::wstring& path) {
    std::string out;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return out;
    char buf[65536];
    DWORD got = 0;
    while (ReadFile(f, buf, sizeof(buf), &got, nullptr) && got) out.append(buf, got);
    CloseHandle(f);
    return out;
}

// The newest log in dir\horizon\logs.
static std::string hostLog(const std::wstring& dir) {
    const std::wstring logs = dir + L"\\horizon\\logs\\";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((logs + L"*.log").c_str(), &fd);
    std::wstring newest;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (newest.empty() || wcscmp(fd.cFileName, newest.c_str()) > 0) newest = fd.cFileName;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return newest.empty() ? std::string() : readAll(logs + newest);
}

static bool has(const std::string& log, const char* text) { return log.find(text) != std::string::npos; }

static int testLoader(const std::wstring& dir) {
    HMODULE loader = LoadLibraryW((dir + L"\\dinput8.dll").c_str());
    check(loader != nullptr, "Legacy Loader loads");
    if (!loader) return 1;
    using Fn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, IUnknown*);
    auto create = reinterpret_cast<Fn>(GetProcAddress(loader, "DirectInput8Create"));
    check(create != nullptr, "DirectInput8Create exported");
    IDirectInput8W* di = nullptr;
    const HRESULT hr = create ? create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W, reinterpret_cast<void**>(&di), nullptr) : E_FAIL;
    check(SUCCEEDED(hr) && di, "DirectInput8Create returns a DirectInput object");
    if (di) di->Release();
    check(GetFileAttributesW((dir + L"\\chain_called.txt").c_str()) != INVALID_FILE_ATTRIBUTES, "the call went through dinput8.chain.dll");
    check(GetModuleHandleW((dir + L"\\horizon\\host.dll").c_str()) != nullptr, "horizon\\host.dll was loaded");
    const std::string log = hostLog(dir);
    check(has(log, "host stays OFF"), "unknown exe: the host stays off and logs why");
    check(!has(log, "d3d:"), "unknown exe: nothing hooked");
    return g_failed ? 1 : 0;
}

static bool savePng(IDirect3DDevice9* dev, const wchar_t* path) {
    IDirect3DSurface9* back = nullptr;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back))) return false;
    D3DSURFACE_DESC desc;
    back->GetDesc(&desc);
    IDirect3DSurface9* sys = nullptr;
    bool ok = false;
    if (SUCCEEDED(dev->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &sys, nullptr)) &&
        SUCCEEDED(dev->GetRenderTargetData(back, sys))) {
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
            std::vector<BYTE> rgb(static_cast<size_t>(desc.Width) * desc.Height * 3);
            for (UINT y = 0; y < desc.Height; y++) {
                const BYTE* row = static_cast<const BYTE*>(lr.pBits) + static_cast<size_t>(y) * lr.Pitch;
                for (UINT x = 0; x < desc.Width; x++) memcpy(&rgb[(static_cast<size_t>(y) * desc.Width + x) * 3], row + x * 4, 3);
            }
            sys->UnlockRect();
            IWICImagingFactory* factory = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
                IWICStream* stream = nullptr;
                IWICBitmapEncoder* enc = nullptr;
                IWICBitmapFrameEncode* frame = nullptr;
                if (SUCCEEDED(factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path, GENERIC_WRITE)) &&
                    SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
                    SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) &&
                    SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(desc.Width, desc.Height))) {
                    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
                    frame->SetPixelFormat(&fmt);
                    ok = SUCCEEDED(frame->WritePixels(desc.Height, desc.Width * 3, static_cast<UINT>(rgb.size()), rgb.data())) &&
                         SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
                }
                if (frame) frame->Release();
                if (enc) enc->Release();
                if (stream) stream->Release();
                factory->Release();
            }
        }
    }
    if (sys) sys->Release();
    back->Release();
    return ok;
}

static int g_w = 1600, g_h = 900; // size=WxH: back buffer (UI screens at other resolutions)
static bool g_runtimeLoad = false; // runtime-load: switch modules on after the device exists
static bool g_crash = false;       // crash: crashmenu/crashoverlay throw while drawing, then the host's own frame throws
static bool g_chain = false;       // chain: another mod's hook in front of the host's in the device table (testChain)

static size_t countOf(const std::string& log, const char* text) {
    size_t n = 0;
    for (size_t at = log.find(text); at != std::string::npos; at = log.find(text, at + 1)) n++;
    return n;
}

// widgets / widgets-anchored: the sample's Clock widget (a HUD panel kept on screen) through what a play session
// does to it: menu closed, map load, race start, checkpoint, finish, race end, the next map, the game menu, the
// Horizon menu, Resets at the same and at a smaller size and back. It must stay on screen the whole time, at the
// place saved in host.json (run_tests.cmd seeds it), and come back there after the smaller window.
//   widgets:          a pixel entry from 0.3.0 at 1300,40
//   widgets-anchored: the shared setup (HORIZON_SETUP_DIR) with an anchored entry: right edge, 10 % of the
//                     width from it, 40/900 of the height from the top
static bool g_widgets = false, g_anchored = false;

static void testWidgets(HMODULE host, IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS& pp, HWND hwnd, const std::wstring& dir) {
    using PanelFn = int(__cdecl*)(const char*, const char*, float*);
    using EventFn = int(__cdecl*)(int, const char*);
    using FaultFn = int(__cdecl*)(int);
    auto panel = reinterpret_cast<PanelFn>(GetProcAddress(host, "HorizonHost_TestPanel"));
    auto event = reinterpret_cast<EventFn>(GetProcAddress(host, "HorizonHost_TestEvent"));
    auto overlay = reinterpret_cast<FaultFn>(GetProcAddress(host, "HorizonHost_TestOverlayFault"));
    check(panel && event && overlay, "widgets: test exports (TestPanel, TestEvent, TestOverlayFault)");
    if (!panel || !event || !overlay) return;
    auto frames = [&](int n) {
        for (int i = 0; i < n; i++) {
            dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(24, 30, 52), 1.0f, 0);
            dev->BeginScene();
            dev->EndScene();
            dev->Present(nullptr, nullptr, nullptr, nullptr);
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        }
    };
    auto resize = [&](int w, int h) {
        SetWindowPos(hwnd, nullptr, 0, 0, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        pp.BackBufferWidth = static_cast<UINT>(w);
        pp.BackBufferHeight = static_cast<UINT>(h);
        const HRESULT r = dev->Reset(&pp);
        char what[96];
        snprintf(what, sizeof(what), "widgets: Reset to %dx%d", w, h);
        check(SUCCEEDED(r), what);
        frames(6);
    };
    float r[6] = {};
    // where it belongs at this size
    auto expected = [&](float screenW, float screenH, float w, float& ex, float& ey) {
        if (g_anchored) {
            ex = screenW - 0.1f * screenW - w;
            ey = std::floor(40.0f / 900.0f * screenH + 0.5f);
        } else {
            ex = 1300.0f;
            ey = 40.0f;
        }
        ex = std::floor(ex + 0.5f);
    };
    auto onScreenAtPlace = [&](const char* when) {
        const int shown = panel("sample", "clock", r);
        float ex, ey;
        expected(static_cast<float>(g_w), static_cast<float>(g_h), r[2], ex, ey);
        char what[160];
        snprintf(what, sizeof(what), "widgets: %s: Clock on screen at its place (%.0f,%.0f, wanted %.0f,%.0f)", when, r[0], r[1], ex, ey);
        check(shown == 1 && std::fabs(r[0] - ex) <= 1.5f && std::fabs(r[1] - ey) <= 1.5f, what);
    };

    overlay(3); // the Horizon menu closed: widgets alone on screen
    frames(6);
    check((overlay(0) & 1) == 0, "widgets: menu closed");
    onScreenAtPlace("menu closed");
    const struct {
        int type;
        const char* map;
        const char* what;
    } steps[] = {
        {HORIZON_EVENT_MAP_LOADED, "A01-Race", "map loaded"},
        {HORIZON_EVENT_RACE_START, nullptr, "race start"},
        {HORIZON_EVENT_CHECKPOINT, nullptr, "checkpoint"},
        {HORIZON_EVENT_RESPAWN, nullptr, "respawn"},
        {HORIZON_EVENT_FINISH, nullptr, "finish"},
        {HORIZON_EVENT_RACE_END, nullptr, "race end"},
        {HORIZON_EVENT_MAP_LOADED, "A02-Race", "next map loaded"},
        {HORIZON_EVENT_RACE_START, nullptr, "next race start"},
        {HORIZON_EVENT_FINISH, nullptr, "next finish"},
        {HORIZON_EVENT_MENU_ENTERED, nullptr, "game menu"},
        {HORIZON_EVENT_MAP_LOADED, "A03-Race", "third map loaded"},
    };
    for (const auto& s : steps) {
        event(s.type, s.map);
        frames(4);
        onScreenAtPlace(s.what);
    }
    overlay(2);
    frames(4);
    onScreenAtPlace("Horizon menu open");
    overlay(3);
    frames(4);
    onScreenAtPlace("Horizon menu closed again");
    resize(g_w, g_h); // a Reset at the same size (the game does one per map load on some setups)
    onScreenAtPlace("Reset, same size");

    // a smaller window: kept on screen, at the right edge, without losing the saved place
    const int bigW = g_w, bigH = g_h;
    g_w = 1024;
    g_h = 768;
    resize(g_w, g_h);
    const int shown = panel("sample", "clock", r);
    check(shown == 1 && r[0] >= 0.0f && r[0] + r[2] <= 1024.5f && r[1] >= 0.0f && r[1] + r[3] <= 768.5f, "widgets: 1024x768: Clock fully on screen");
    check(r[0] > 512.0f, "widgets: 1024x768: still on the right side");
    if (g_anchored) onScreenAtPlace("1024x768, anchored to the right edge");
    else check(std::fabs(r[4] - 1300.0f) < 0.5f && std::fabs(r[5] - 40.0f) < 0.5f, "widgets: 1024x768: the saved place stays 1300,40");
    event(HORIZON_EVENT_MAP_LOADED, "A04-Race");
    frames(4);
    check(panel("sample", "clock", r) == 1, "widgets: 1024x768: map loaded, Clock still on screen");
    g_w = bigW;
    g_h = bigH;
    resize(g_w, g_h);
    onScreenAtPlace("back to the first size");
    // suspend_widgets (ABI 1.5): hidden while the request stands, back at its place when it is taken back
    using SuspendFn = int(__cdecl*)(const char*, const char*, const char*, int);
    if (auto suspend = reinterpret_cast<SuspendFn>(GetProcAddress(host, "HorizonHost_TestSuspend"))) {
        check(suspend("sample", "sample", "clo", 1) == 0, "suspend_widgets: request taken");
        frames(4);
        check(panel("sample", "clock", r) == 0, "suspend_widgets: Clock hidden (key prefix \"clo\")");
        suspend("sample", "sample", "x-", 1); // another prefix: nothing else changes
        suspend("sample", "sample", "clo", 0);
        frames(4);
        onScreenAtPlace("suspend_widgets: request taken back");
        suspend("sample", "sample", "x-", 0);
        check(has(hostLog(dir), "widgets of sample clo hidden for now") && has(hostLog(dir), "widgets of sample clo shown again"),
              "suspend_widgets: logged");
    } else {
        check(false, "suspend_widgets: test export HorizonHost_TestSuspend");
    }
    std::string l = hostLog(dir);
    check(!has(l, "crashed"), "widgets: no plugin crashed");
    if (g_anchored) {
        check(has(l, "setup: shared ("), "shared setup: the host reads the shared setup");
        check(has(l, "bridge: off"), "shared setup: the TM Horizon switch stays per game (bridge.enabled in the shared file is ignored)");
    }
    overlay(2); // as the other runs: the menu open for what follows
    frames(4);
}

// The "game's" window procedure (under the host's): counts the key messages that reach it.
static int g_gameDown[256], g_gameUp[256], g_gameChar[256], g_gameMoves, g_gameClickDown, g_gameClickUp;
static LRESULT CALLBACK gameWndProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_MOUSEMOVE) g_gameMoves++;
    if (msg == WM_LBUTTONDOWN) g_gameClickDown++;
    if (msg == WM_LBUTTONUP) g_gameClickUp++;
    if (w < 256) {
        if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) g_gameDown[w]++;
        if (msg == WM_KEYUP || msg == WM_SYSKEYUP) g_gameUp[w]++;
        if (msg == WM_CHAR || msg == WM_SYSCHAR) g_gameChar[w]++;
    }
    return DefWindowProcW(h, msg, w, l);
}

// keys: typing in the open menu must not reach the game (Enter/Backspace respawn the car in TrackMania), the game's
// keys with the menu closed must, and a release always must when the game saw the press. Window messages through
// the host's real window procedure; the DirectInput side by the host's "input held back" bit (the filtering itself
// is in the unit tests, input_gate.h).
static bool g_keys = false;
static std::wstring g_cpPath; // cp=<path>: then Competition Patch appears late (end of testKeys)
static void testKeys(HMODULE host, HWND hwnd, const std::wstring& dir, const std::function<void(int)>& frames) {
    using FaultFn = int(__cdecl*)(int);
    auto overlay = reinterpret_cast<FaultFn>(GetProcAddress(host, "HorizonHost_TestOverlayFault"));
    check(overlay != nullptr, "keys: test export HorizonHost_TestOverlayFault");
    if (!overlay) return;
    auto reset = [] {
        memset(g_gameDown, 0, sizeof(g_gameDown));
        memset(g_gameUp, 0, sizeof(g_gameUp));
        memset(g_gameChar, 0, sizeof(g_gameChar));
    };
    auto press = [&](WPARAM vk, wchar_t ch) {
        SendMessageW(hwnd, WM_KEYDOWN, vk, 1);
        if (ch) SendMessageW(hwnd, WM_CHAR, ch, 1);
    };
    auto release = [&](WPARAM vk) { SendMessageW(hwnd, WM_KEYUP, vk, 0xC0000001); };
    overlay(2);
    frames(3);
    check((overlay(0) & 5) == 5, "keys: menu open, game input held back");
    reset();
    press(VK_RETURN, L'\r');
    release(VK_RETURN);
    press(VK_BACK, L'\b');
    release(VK_BACK);
    press('A', L'a');
    release('A');
    check(g_gameDown[VK_RETURN] + g_gameUp[VK_RETURN] + g_gameChar['\r'] == 0, "keys: menu open, Enter does not reach the game");
    check(g_gameDown[VK_BACK] + g_gameUp[VK_BACK] + g_gameChar['\b'] == 0, "keys: menu open, Backspace does not reach the game");
    check(g_gameDown['A'] + g_gameUp['A'] + g_gameChar['a'] == 0, "keys: menu open, letters do not reach the game");
    // SetCursorPos from anyone but Horizon (TMNF/TMUF put the Windows pointer back to the middle of the window) waits
    // while Horizon shows its pointer: the gate is in user32 itself, this program's calls are "the game's"
    POINT home = {}, now = {};
    GetCursorPos(&home);
    check(has(hostLog(dir), "SetCursorPos waits while Horizon shows its pointer (every module but Horizon, in user32)"),
          "pointer: SetCursorPos gated in user32 (every caller, not only the exe's import)");
    check((overlay(0) & 16) != 0, "pointer: menu open, the game's SetCursorPos held");
    check((overlay(0) & 32) != 0, "pointer: menu open, the game's DirectInput mouse held back");
    SetCursorPos(home.x + 41, home.y + 27);
    GetCursorPos(&now);
    check(now.x == home.x && now.y == home.y, "pointer: menu open, the game does not move the Windows pointer");
    check(has(hostLog(dir), "while Horizon shows its pointer: held back (first held call from there)") && has(hostLog(dir), "from host_test.exe+"),
          "pointer: the held call is logged with the module that made it");
    g_gameMoves = 0;
    SendMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(100, 100));
    check(g_gameMoves == 0, "pointer: menu open, WM_MOUSEMOVE does not reach the game");
    // menu closed: the game gets its keys
    overlay(3);
    frames(3);
    check((overlay(0) & 5) == 0, "keys: menu closed, game input not held");
    check((overlay(0) & 16) == 0, "pointer: menu closed, the game's SetCursorPos not held");
    check((overlay(0) & 32) == 0, "pointer: menu closed, the game's DirectInput mouse back");
    g_gameMoves = 0;
    SendMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(100, 100));
    check(g_gameMoves == 1, "pointer: menu closed, WM_MOUSEMOVE reaches the game");
    SetCursorPos(home.x + 41, home.y + 27);
    GetCursorPos(&now);
    const bool movable = now.x == home.x + 41 && now.y == home.y + 27;
    if (movable) check(true, "pointer: menu closed, the game moves the Windows pointer again");
    else printf("SKIP  pointer: this desktop does not move the pointer (menu closed)\n");
    // the bar: the pointer touches the top edge (menu closed) -> from the next frame the mouse is Horizon's, before
    // the bar has slid in; moved away -> the game's again. SetCursorPos through GetProcAddress (past any import) is
    // held as well while the bar is shown; the pointer is then moved like a real mouse (SendInput).
    using SetPosFn = BOOL(WINAPI*)(int, int);
    auto realSetPos = reinterpret_cast<SetPosFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetCursorPos"));
    auto mouseTo = [](int x, int y) {
        const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        INPUT in = {};
        in.type = INPUT_MOUSE;
        in.mi.dx = static_cast<LONG>(((x - vx) * 65535LL + vw / 2) / (vw > 1 ? vw - 1 : 1));
        in.mi.dy = static_cast<LONG>(((y - vy) * 65535LL + vh / 2) / (vh > 1 ? vh - 1 : 1));
        in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        SendInput(1, &in, sizeof(in));
        Sleep(30);
    };
    POINT topEdge = {200, 0};
    ClientToScreen(hwnd, &topEdge);
    SetForegroundWindow(hwnd);
    if (realSetPos) realSetPos(topEdge.x, topEdge.y);
    frames(1);
    GetCursorPos(&now);
    if (movable && GetForegroundWindow() == hwnd && now.x == topEdge.x && now.y == topEdge.y) {
        check((overlay(0) & 32) != 0, "pointer: at the top edge (the bar), the game's DirectInput mouse held back from the first frame");
        frames(3);
        check((overlay(0) & 48) == 48, "pointer: the bar shown, mouse and SetCursorPos held");
        realSetPos(topEdge.x + 40, topEdge.y + 300); // what TMNF does in a race: put the pointer back
        GetCursorPos(&now);
        check(now.x == topEdge.x && now.y == topEdge.y, "pointer: the bar shown, SetCursorPos by GetProcAddress does not move the pointer");
        g_gameMoves = 0;
        SendMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(200, 0));
        check(g_gameMoves == 0, "pointer: the bar shown, WM_MOUSEMOVE does not reach the game");
        mouseTo(topEdge.x, topEdge.y + 300); // well below the bar, like the player's mouse
        for (int i = 0; i < 400 && (overlay(0) & 48) != 0; i++) { // the bar lingers, then slides out
            frames(1);
            Sleep(10);
        }
        check((overlay(0) & 48) == 0, "pointer: away from the bar (it slid out), the game's mouse and SetCursorPos back");
        g_gameMoves = 0;
        SendMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(200, 300));
        check(g_gameMoves >= 1, "pointer: away from the bar, WM_MOUSEMOVE reaches the game again");
    } else {
        printf("SKIP  pointer: the bar (this window is not in front or the pointer does not move)\n");
    }
    if (realSetPos) realSetPos(home.x, home.y);
    reset();
    press(VK_RETURN, L'\r');
    release(VK_RETURN);
    press(VK_BACK, 0);
    release(VK_BACK);
    check(g_gameDown[VK_RETURN] == 1 && g_gameChar['\r'] == 1 && g_gameUp[VK_RETURN] == 1, "keys: menu closed, Enter reaches the game");
    check(g_gameDown[VK_BACK] == 1 && g_gameUp[VK_BACK] == 1, "keys: menu closed, Backspace reaches the game");
    // a key the game holds when the menu opens: its release reaches the game while the menu is open
    reset();
    press(VK_LEFT, 0);
    overlay(2);
    frames(3);
    SendMessageW(hwnd, WM_KEYDOWN, VK_LEFT, 0x40000001); // auto-repeat while the menu is open: held back
    release(VK_LEFT);
    check(g_gameDown[VK_LEFT] == 1 && g_gameUp[VK_LEFT] == 1, "keys: release of a key held into the menu is forwarded");
    // pressed while the menu is open, released after it closed: the release is forwarded
    reset();
    press(VK_UP, 0);
    overlay(3);
    frames(3);
    release(VK_UP);
    check(g_gameDown[VK_UP] == 0 && g_gameUp[VK_UP] == 1, "keys: release after the menu closed is forwarded");
    // 2026-12-06 (TMUF): the modules with a window or an overlay switched off in the menu, the menu closed with the
    // pointer over it. Then nothing of Horizon is on screen and no ImGui frame runs: its "the mouse is over a window"
    // of the last frame drawn swallowed every click of the game, and the clicks queued meanwhile closed the menu the
    // moment it opened again.
    using SetFn = int(__cdecl*)(const char*, int);
    auto setEnabled = reinterpret_cast<SetFn>(GetProcAddress(host, "HorizonHost_TestSetPluginEnabled"));
    check(setEnabled != nullptr, "clicks: test export HorizonHost_TestSetPluginEnabled");
    if (setEnabled) {
        RECT rc = {};
        GetClientRect(hwnd, &rc);
        const LPARAM mid = MAKELPARAM(rc.right / 2, rc.bottom / 2); // on the menu
        overlay(2);
        frames(3);
        setEnabled("sample", 0); // its clock window and overlay go
        SendMessageW(hwnd, WM_MOUSEMOVE, 0, mid);
        frames(3);
        overlay(3);
        for (int i = 0; i < 500 && (overlay(0) & 64) != 0; i++) { // a toast may still fade out
            frames(1);
            Sleep(10);
        }
        check((overlay(0) & 64) == 0, "clicks: menu closed, nothing of Horizon on screen: no ImGui frame runs");
        g_gameClickDown = g_gameClickUp = 0;
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, mid);
        SendMessageW(hwnd, WM_LBUTTONUP, 0, mid);
        check(g_gameClickDown == 1 && g_gameClickUp == 1, "clicks: menu closed over the pointer, no frame running: clicks reach the game");
        frames(3);
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, mid);
        SendMessageW(hwnd, WM_LBUTTONUP, 0, mid);
        press(VK_ESCAPE, 0);
        release(VK_ESCAPE);
        check(g_gameClickDown == 2 && g_gameClickUp == 2, "clicks: a second click reaches the game");
        overlay(2);
        frames(6);
        check((overlay(0) & 65) == 65, "clicks: the game's clicks and Esc from before do not close the menu opened again");
        setEnabled("sample", 1);
        frames(3);
    }
    overlay(2); // as the other runs: the menu open for what follows
    frames(3);
    if (g_cpPath.empty()) return;

    // cp=<path>: Competition Patch (a stand-in DLL named TMCompPatch.dll) appears after the host hooked DirectInput.
    // Within a second the host must hand everything back: DirectInput slots point into dinput8.dll again, nothing
    // is held back, and every key message reaches the game although the menu is open.
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    wcscat_s(sys, L"\\dinput8.dll");
    HMODULE dinput = LoadLibraryW(sys);
    using Create8Fn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
    auto create8 = dinput ? reinterpret_cast<Create8Fn>(GetProcAddress(dinput, "DirectInput8Create")) : nullptr;
    IDirectInput8W* di = nullptr;
    IDirectInputDevice8W* kb = nullptr;
    if (create8 && SUCCEEDED(create8(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W, reinterpret_cast<void**>(&di), nullptr)) && di)
        di->CreateDevice(GUID_SysKeyboard, &kb, nullptr);
    check(kb != nullptr, "cp late: a DirectInput keyboard device to look at its method table");
    if (!kb) return;
    auto slotModule = [&](int slot) {
        void** table = *reinterpret_cast<void***>(kb);
        HMODULE m = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(table[slot]), &m);
        return m;
    };
    check(slotModule(9) == host && slotModule(10) == host, "cp late: before, GetDeviceState/GetDeviceData go through host.dll");
    check((overlay(0) & 4) == 4, "cp late: before, the menu holds the game input back");
    HMODULE cp = LoadLibraryW(g_cpPath.c_str());
    check(cp != nullptr, "cp late: stand-in TMCompPatch.dll loaded after the host");
    Sleep(1100); // the host looks at most once a second
    frames(2);
    check(slotModule(9) == dinput && slotModule(10) == dinput, "cp late: DirectInput slots restored to dinput8.dll");
    check((overlay(0) & 5) == 1, "cp late: menu still open, nothing held back");
    check((overlay(0) & 48) == 0, "cp late: menu still open, the mouse and SetCursorPos not held");
    const std::string l = hostLog(dir);
    check(countOf(l, "input: Competition Patch is loaded: Horizon leaves the game's input alone, DirectInput slots restored") == 1,
          "cp late: logged once");
    reset();
    press(VK_RETURN, L'\r');
    release(VK_RETURN);
    press(VK_BACK, L'\b');
    release(VK_BACK);
    check(g_gameDown[VK_RETURN] == 1 && g_gameChar['\r'] == 1 && g_gameUp[VK_RETURN] == 1 && g_gameDown[VK_BACK] == 1 && g_gameUp[VK_BACK] == 1,
          "cp late: menu open, every key message reaches the game untouched");
    kb->Release();
    di->Release();
}

// chain: another mod's hook in the device's method table in front of the host's (TM Vibrant Shaders 2.2 puts its
// Present and Reset there when RivaTuner cut its inline hook out). One that calls on into what it found must stay
// there (the game's Presents still reach the host), a Reset goes through both once; one that does not call on gets
// the host in front of it again within a second, and still runs.
using PresentFn = HRESULT(APIENTRY*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using ResetFn = HRESULT(APIENTRY*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
static PresentFn g_modNextPresent = nullptr;
static ResetFn g_modNextReset = nullptr;
static int g_modPresents = 0, g_modResets = 0, g_swallowed = 0;
static thread_local int t_modDepth = 0;
static HRESULT APIENTRY modPresent(IDirect3DDevice9* d, const RECT* s, const RECT* t, HWND w, const RGNDATA* r) {
    if (t_modDepth) return g_modNextPresent(d, s, t, w, r);
    t_modDepth++;
    g_modPresents++;
    const HRESULT hr = g_modNextPresent(d, s, t, w, r);
    t_modDepth--;
    return hr;
}
static HRESULT APIENTRY modReset(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* p) {
    if (t_modDepth) return g_modNextReset(d, p);
    t_modDepth++;
    g_modResets++;
    const HRESULT hr = g_modNextReset(d, p);
    t_modDepth--;
    return hr;
}
static HRESULT APIENTRY swallowPresent(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*) {
    g_swallowed++; // an old wrapper that took the slot and calls nothing on
    return D3D_OK;
}
static void putSlot(void** table, int slot, void* value) {
    DWORD old = 0;
    VirtualProtect(&table[slot], sizeof(void*), PAGE_EXECUTE_READWRITE, &old);
    table[slot] = value;
    VirtualProtect(&table[slot], sizeof(void*), old, &old);
}

static void testChain(HMODULE host, IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS& pp, const std::wstring& dir) {
    void** table = *reinterpret_cast<void***>(dev);
    auto inHost = [&](void* p) {
        HMODULE m = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(p), &m);
        return m == host;
    };
    auto present = [&](int ms) {
        const ULONGLONG end = GetTickCount64() + static_cast<ULONGLONG>(ms);
        while (GetTickCount64() < end) {
            dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(24, 30, 52), 1.0f, 0);
            dev->BeginScene();
            dev->EndScene();
            dev->Present(nullptr, nullptr, nullptr, nullptr);
            Sleep(10);
        }
    };
    check(inHost(table[17]) && inHost(table[16]), "chain: Present and Reset in the table are the host's");
    g_modNextPresent = reinterpret_cast<PresentFn>(table[17]);
    g_modNextReset = reinterpret_cast<ResetFn>(table[16]);
    putSlot(table, 17, reinterpret_cast<void*>(&modPresent));
    putSlot(table, 16, reinterpret_cast<void*>(&modReset));
    present(1600); // three of the host's checks
    check(table[17] == reinterpret_cast<void*>(&modPresent) && table[16] == reinterpret_cast<void*>(&modReset),
          "chain: a hook in front of the host's that calls it stays in the table");
    check(g_modPresents > 20, "chain: its Present runs");
    std::string l = hostLog(dir);
    check(countOf(l, "and the game's Presents still reach ours: left in place") == 2, "chain: left in place, logged once per slot");
    const size_t resets = countOf(l, "d3d: Reset -> 0x00000000");
    check(SUCCEEDED(dev->Reset(&pp)), "chain: Reset through both");
    check(g_modResets == 1 && countOf(hostLog(dir), "d3d: Reset -> 0x00000000") == resets + 1, "chain: the Reset reached each once");
    present(200);

    putSlot(table, 17, reinterpret_cast<void*>(&swallowPresent));
    present(1600);
    check(inHost(table[17]), "chain: a hook that does not call the host's: the host in front of it again");
    const int swallowed = g_swallowed;
    present(100);
    check(g_swallowed > swallowed, "chain: and it still runs, after the host's");
    // Reset goes by the same Presents (src/host/d3dchain.h): the host in front of the mod's Reset too, which calls
    // the host's again: a Reset still reaches each once.
    check(inHost(table[16]), "chain: Reset with it: the host in front");
    l = hostLog(dir);
    const size_t resetsBefore = countOf(l, "d3d: Reset -> 0x00000000");
    check(SUCCEEDED(dev->Reset(&pp)), "chain: Reset with the host in front of the mod's");
    check(g_modResets == 2 && countOf(hostLog(dir), "d3d: Reset -> 0x00000000") == resetsBefore + 1, "chain: the Reset reached each once again");
    check(has(l, "d3d: the device's Present slot was written over and no Present reached ours"), "chain: put in front logged");
    // left so: the device is released right after
}

static int testHost(const std::wstring& dir, bool safe, int expectPlugin, bool expectAbi12, const std::wstring& shot) {
    struct Info {
        unsigned api, size, flags;
        const wchar_t* path;
    };
    SetEnvironmentVariableW(L"HORIZON_TEST_MENU", L"1");
    SetEnvironmentVariableW(L"HORIZON_TEST_SAVE_REPLAY", L"1"); // the sample calls save_replay once in Init
    HMODULE host = LoadLibraryW((dir + L"\\horizon\\host.dll").c_str());
    check(host != nullptr, "host.dll loads");
    if (!host) return 1;
    using InitFn = int(__cdecl*)(const Info*);
    auto init = reinterpret_cast<InitFn>(GetProcAddress(host, "HorizonHostInit"));
    Info info = {1, sizeof(Info), (safe ? 1u : 0u) | 2u, L""};
    check(init && init(&info) == 1, "HorizonHostInit (test mode) starts the host");
    std::string log = hostLog(dir);
    check(has(log, "Horizon Client (host"), "log file written in horizon\\logs");
    if (safe) check(has(log, "safe mode"), "safe mode logged");
    if (expectPlugin == 1) check(has(log, "[sample] started"), "the sample plugin started");
    if (expectPlugin == 0) check(!has(log, "[sample] started"), "the sample plugin did not start");

    // a D3D9 device on a hidden window, created the way the game does it
    WNDCLASSW wc = {};
    wc.lpfnWndProc = gameWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"HorizonHostTest";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"Horizon host test", WS_POPUP, 0, 0, g_w, g_h, nullptr, nullptr, wc.hInstance, nullptr);
    HMODULE d3d9 = LoadLibraryW(L"d3d9.dll");
    using Create9 = IDirect3D9*(WINAPI*)(UINT);
    auto create = reinterpret_cast<Create9>(GetProcAddress(d3d9, "Direct3DCreate9"));
    IDirect3D9* d3d = create ? create(D3D_SDK_VERSION) : nullptr;
    check(d3d != nullptr, "Direct3DCreate9");
    if (!d3d) return 1;
    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_COPY;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferWidth = static_cast<UINT>(g_w);
    pp.BackBufferHeight = static_cast<UINT>(g_h);
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    pp.hDeviceWindow = hwnd;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    IDirect3DDevice9* dev = nullptr;
    const HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
    check(SUCCEEDED(hr) && dev, "CreateDevice (HAL, depth buffer)");
    if (!dev) return 1;
    for (int i = 0; i < 30; i++) {
        dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(20 + i, 30, 50), 1.0f, 0);
        dev->BeginScene();
        dev->EndScene();
        dev->Present(nullptr, nullptr, nullptr, nullptr);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(15); // the menu fades in over ~0.2 s
    }
    auto frames = [&](int n) {
        for (int i = 0; i < n; i++) {
            dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(24, 30, 52), 1.0f, 0);
            dev->BeginScene();
            dev->EndScene();
            dev->Present(nullptr, nullptr, nullptr, nullptr);
        }
    };
    if (g_runtimeLoad) {
        // modules that were off at start: switched on while the "game" runs (host.json plugin.<id>.enabled 0)
        using SetFn = int(__cdecl*)(const char*, int);
        auto setEnabled = reinterpret_cast<SetFn>(GetProcAddress(host, "HorizonHost_TestSetPluginEnabled"));
        check(setEnabled != nullptr, "test export HorizonHost_TestSetPluginEnabled");
        if (setEnabled) {
            check(!has(hostLog(dir), "[sample] started"), "runtime load: the sample is off at start");
            check(setEnabled("sample", 1) == 1, "runtime load: switch the sample on");
            frames(3);
            std::string l = hostLog(dir);
            check(has(l, "[sample] started"), "runtime load: the sample ran Init while the game runs");
            check(has(l, "[sample] loaded while the game runs"), "runtime load: logged as loaded while running");
            check(has(l, "panel \"clock\" (Clock), in its own window"), "runtime load: its HUD panel appeared");
            for (int cycle = 0; cycle < 3; cycle++) { // off and on again: live toggle, no second Init
                setEnabled("sample", 0);
                frames(2);
                setEnabled("sample", 1);
                frames(2);
            }
            l = hostLog(dir);
            size_t inits = 0;
            for (size_t at = l.find("[sample] started"); at != std::string::npos; at = l.find("[sample] started", at + 1)) inits++;
            check(inits == 1, "runtime load: three off/on cycles, Init ran once");
            // off and on again across a map change: the sample gets the map it missed, once, and nothing it knows already
            using EventFn = int(__cdecl*)(int, const char*);
            auto event = reinterpret_cast<EventFn>(GetProcAddress(host, "HorizonHost_TestEvent"));
            check(event != nullptr, "test export HorizonHost_TestEvent");
            if (event) {
                auto count = [&](const char* text) { return countOf(hostLog(dir), text); };
                event(HORIZON_EVENT_MAP_LOADED, "B01-Race");
                frames(2);
                check(count("[sample] map loaded: B01-Race") == 1, "off/on: the first map reaches the sample");
                setEnabled("sample", 0);
                frames(2);
                setEnabled("sample", 1);
                frames(3);
                check(count("[sample] map loaded: B01-Race") == 1, "off/on: the same map is not sent again");
                setEnabled("sample", 0);
                frames(2);
                event(HORIZON_EVENT_MAP_LOADED, "B02-Race");
                frames(2);
                check(count("[sample] map loaded: B02-Race") == 0, "off/on: no events while it is off");
                setEnabled("sample", 1);
                frames(3);
                check(count("[sample] map loaded: B02-Race") == 1, "off/on: the map loaded meanwhile is sent when it is on again");
                const size_t menus = count("[sample] menu entered");
                setEnabled("sample", 0);
                frames(2);
                event(HORIZON_EVENT_MENU_ENTERED, nullptr);
                frames(2);
                setEnabled("sample", 1);
                frames(3);
                check(count("[sample] menu entered") == menus + 1, "off/on: back in the menu meanwhile is sent when it is on again");
                setEnabled("sample", 0);
                frames(2);
                setEnabled("sample", 1);
                frames(3);
                check(count("[sample] menu entered") == menus + 1 && count("[sample] map loaded: B02-Race") == 1,
                      "off/on: nothing missed, nothing sent");
            }
            // a startup_only module (tests: abi12 with "startup_only": true) is not loaded, it asks for a restart
            setEnabled("abi12", 1);
            frames(2);
            l = hostLog(dir);
            check(has(l, "needs a restart: this module hooks the game at start"), "startup_only: switching on says needs a restart");
            check(!has(l, "[abi12] started"), "startup_only: not loaded while running");
        }
    }
    if (g_widgets) testWidgets(host, dev, pp, hwnd, dir);
    if (g_keys) testKeys(host, hwnd, dir, frames);
    // Reset as the game does on a resolution change: the overlay must survive it
    const HRESULT rr = dev->Reset(&pp);
    check(SUCCEEDED(rr), "Reset through the hook");
    for (int i = 0; i < 10; i++) {
        dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(24, 30, 52), 1.0f, 0);
        dev->BeginScene();
        dev->EndScene();
        dev->Present(nullptr, nullptr, nullptr, nullptr);
    }
    if (!shot.empty()) {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        check(savePng(dev, shot.c_str()), "frame saved as PNG");
        // handshake for mods that are not plugins (TMVS): UI state, capture, version
        using U32Fn = uint32_t(__cdecl*)(void);
        using SetFn = void(__cdecl*)(int);
        auto uiState = reinterpret_cast<U32Fn>(GetProcAddress(host, "HorizonHost_GetUiState"));
        auto setCapture = reinterpret_cast<SetFn>(GetProcAddress(host, "HorizonHost_SetCaptureActive"));
        auto version = reinterpret_cast<U32Fn>(GetProcAddress(host, "HorizonHost_Version"));
        check(uiState && setCapture && version, "handshake exports present");
        if (uiState && setCapture && version) {
            check(version() == 0x000405u, "HorizonHost_Version = 0.4.5");
            check((uiState() & 1u) != 0, "UI state: menu open");
            if (expectPlugin == 1) check((uiState() & 4u) != 0, "UI state: the sample's Clock window is on screen");
            setCapture(1);
            dev->Present(nullptr, nullptr, nullptr, nullptr);
            check(uiState() == 0, "UI state 0 while capturing");
            setCapture(0);
            dev->Present(nullptr, nullptr, nullptr, nullptr);
            check((uiState() & 1u) != 0, "menu back after capture");
        }
        // ABI 1.13: the widgets chosen for videos drawn into a frame of another size than the window (an export)
        using DrawFn = int(__cdecl*)(void*, void*, int, int, int, int, int, int);
        auto drawVideo = reinterpret_cast<DrawFn>(GetProcAddress(host, "HorizonHost_DrawVideoWidgets"));
        check(drawVideo != nullptr, "export HorizonHost_DrawVideoWidgets");
        if (drawVideo && expectPlugin == 1) {
            IDirect3DSurface9* rt = nullptr;
            IDirect3DSurface9* sys = nullptr;
            const int vw = 1280, vh = 720;
            check(SUCCEEDED(dev->CreateRenderTarget(vw, vh, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, nullptr)) && rt, "video: a 1280x720 target");
            check(SUCCEEDED(dev->CreateOffscreenPlainSurface(vw, vh, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr)) && sys, "video: its read-back");
            auto litPixels = [&]() {
                int lit = 0;
                D3DLOCKED_RECT lr = {};
                if (FAILED(dev->GetRenderTargetData(rt, sys)) || FAILED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) return -1;
                for (int y = 0; y < vh; y++) {
                    const uint32_t* row = reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(lr.pBits) + y * lr.Pitch);
                    for (int x = 0; x < vw; x++)
                        if ((row[x] & 0x00ffffffu) != 0) lit++;
                }
                sys->UnlockRect();
                return lit;
            };
            if (rt && sys) {
                IDirect3DSurface9* back = nullptr;
                dev->GetRenderTarget(0, &back);
                dev->ColorFill(rt, nullptr, D3DCOLOR_ARGB(255, 0, 0, 0));
                check(drawVideo(dev, rt, 0, 0, vw, vh, 2, -1) == 0, "photo: the sample's Clock is not in photos by default");
                check(litPixels() == 0, "photo: nothing drawn");
                const int drawn = drawVideo(dev, rt, 0, 0, vw, vh, 1, 1500);
                check(drawn >= 1, "video: the sample's Clock (Show in videos by default) drawn into the frame");
                check(drawVideo(dev, rt, 0, 0, vw, vh, 1, 1533) >= 1, "video: and into the next frame");
                const int lit = litPixels();
                check(lit > 200, "video: the Clock's pixels are in the frame");
                check(drawVideo(dev, rt, 0, 0, vw + 16, vh, 1, 1566) == -1, "video: a rect outside the target is refused");
                // host 0.4.3: a part of a larger picture (a hi-res photo's tile): the two halves of the frame add up to it
                auto drawPart = reinterpret_cast<DrawFn>(GetProcAddress(host, "HorizonHost_DrawVideoWidgetsPart"));
                check(drawPart != nullptr, "export HorizonHost_DrawVideoWidgetsPart");
                if (drawPart) {
                    dev->ColorFill(rt, nullptr, D3DCOLOR_ARGB(255, 0, 0, 0));
                    drawVideo(dev, rt, 0, 0, vw, vh, 1, 2000);
                    const int whole = litPixels();
                    dev->ColorFill(rt, nullptr, D3DCOLOR_ARGB(255, 0, 0, 0));
                    const int a = drawPart(dev, rt, -vw / 2, 0, vw, vh, 1, 2000);
                    const int left = litPixels(); // the picture's right half, at the target's left
                    dev->ColorFill(rt, nullptr, D3DCOLOR_ARGB(255, 0, 0, 0));
                    const int b = drawPart(dev, rt, vw / 2, 0, vw, vh, 1, 2000);
                    const int right = litPixels(); // the picture's left half, at the target's right
                    char line[160];
                    snprintf(line, sizeof(line), "part: the two halves add up to the frame (%d + %d, whole %d)", left, right, whole);
                    check(a >= 1 && b >= 1 && whole > 200 && std::abs(left + right - whole) <= whole / 50, line);
                    check(drawPart(dev, rt, vw, 0, vw, vh, 1, 2000) == -1 && drawPart(dev, rt, 0, -vh, vw, vh, 1, 2000) == -1,
                          "part: a picture that misses the target is refused");
                }
                check(drawVideo(dev, nullptr, 0, 0, vw, vh, 1, 0) == -1 && drawVideo(dev, rt, 0, 0, vw, vh, 7, 0) == -1, "video: bad arguments refused");
                IDirect3DSurface9* after = nullptr;
                dev->GetRenderTarget(0, &after);
                check(after == back, "video: the device's render target is as before");
                if (after) after->Release();
                if (back) back->Release();
                frames(3);
                check((uiState() & 1u) != 0 && (uiState() & 4u) != 0, "video: the screen's menu and the Clock window still drawn afterwards");
                check(has(hostLog(dir), "video: widgets drawn into"), "video: logged once");
            }
            if (sys) sys->Release();
            if (rt) rt->Release();
        }
    }
    if (g_crash) {
        // the plugins: crashmenu threw in DrawMenu (its page is open), crashoverlay in DrawOverlay
        using FaultFn = int(__cdecl*)(int);
        using U32Fn = uint32_t(__cdecl*)(void);
        auto fault = reinterpret_cast<FaultFn>(GetProcAddress(host, "HorizonHost_TestOverlayFault"));
        auto uiState = reinterpret_cast<U32Fn>(GetProcAddress(host, "HorizonHost_GetUiState"));
        check(fault && uiState, "crash: test export HorizonHost_TestOverlayFault");
        if (fault && uiState) {
            frames(5);
            std::string l = hostLog(dir);
            check(has(l, "[crashmenu] crashed in DrawMenu"), "crash: DrawMenu throw caught");
            check(has(l, "[crashoverlay] crashed in DrawOverlay"), "crash: DrawOverlay access violation caught");
            check(countOf(l, "stopped after an error") == 2, "crash: one toast per module");
            check(!has(l, "[sample] crashed"), "crash: the sample keeps running");
            check(!has(l, "error while drawing") && !has(l, "exception while drawing"), "crash: the host frame never failed");
            check((fault(0) & 9) == 1 && (uiState() & 1u) != 0, "crash: the menu stays open and usable");
            check((uiState() & 4u) != 0, "crash: the sample's Clock window is still drawn");
            // the host's own frame throws inside an open window: menu closed, input back, UI keeps going
            fault(1);
            frames(3);
            l = hostLog(dir);
            check(countOf(l, "overlay: error while drawing: menu closed, input back to the game") == 1, "host fault: logged once");
            check(has(l, "toast: Menu closed"), "host fault: toast");
            check((fault(0) & 15) == 0, "host fault: menu and layout closed, game input not held");
            fault(2);
            frames(3);
            check((fault(0) & 1) == 1 && (uiState() & 1u) != 0, "host fault: the menu opens again");
            check((uiState() & 4u) != 0, "host fault: widgets drawn again");
            // three host faults: the UI stays off, the menu no longer opens, nothing holds the input
            fault(1);
            frames(2);
            fault(1);
            frames(2);
            fault(2);
            frames(2);
            l = hostLog(dir);
            check(has(l, "Horizon UI off until the next start"), "host fault x3: UI off logged");
            check((fault(0) & 15) == 8, "host fault x3: UI off, menu closed, input not held");
            check(uiState() == 0, "host fault x3: UI state 0");
        }
    }
    log = hostLog(dir);
    check(has(log, "CreateDevice hooked in the factory table"), "factory CreateDevice slot hooked");
    check(has(log, "Present and Reset in its method table"), "device Present/Reset hooked");
    check(has(log, "overlay: ready"), "ImGui overlay ready on the device");
    check(has(log, "menu: open"), "menu drawn");
    check(has(log, "d3d: Reset -> 0x00000000"), "Reset seen by the host");
    check(!has(log, "exception while drawing"), "no exception while drawing");
    if (g_runtimeLoad) {
        check(!has(log, "crashed"), "runtime load: no plugin crashed (also after the Reset)");
        check(has(log, "d3d: Reset -> 0x00000000"), "runtime load: Reset after the late load");
    }
    if (expectPlugin == 1) {
        check(has(log, "test: save_replay -> Not supported"), "save_replay: NOT_SUPPORTED outside ESWC");
        check(has(log, "panel \"events\" (Events)"), "panel Events registered");
        check(has(log, "panel \"clock\" (Clock), in its own window"), "HUD panel Clock starts in its own window");
        if (!g_crash) check(!has(log, "crashed"), "no plugin crashed");
    }
    if (expectAbi12) {
        // tests/abi12: built against the 1.2 header, loaded by this 1.3 host
        check(has(log, "[abi12] started"), "ABI 1.2 plugin started");
        check(has(log, "1.2 layout ok"), "ABI 1.2 plugin: host table and host_flags as in 1.2");
        check(has(log, "abi12: pre_present called"), "ABI 1.2 plugin: its pre_present runs");
        check(!has(log, "abi12: FAIL"), "ABI 1.2 plugin: host reads only cb->size of its callbacks (no post_present)");
    }
    if (g_chain) testChain(host, dev, pp, dir);
    dev->Release();
    d3d->Release();
    DestroyWindow(hwnd);
    return g_failed ? 1 : 0;
}

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0); // the process ends with TerminateProcess
    if (argc < 3) {
        printf("usage: host_test loader|host <dir> [safe] [expect-plugin|expect-no-plugin] [shot.png]\n");
        return 2;
    }
    const std::wstring mode = argv[1], dir = argv[2];
    if (mode == L"loader") return testLoader(dir);
    bool safe = false;
    int expect = -1;
    bool abi12 = false;
    std::wstring shot;
    for (int i = 3; i < argc; i++) {
        const std::wstring a = argv[i];
        if (a == L"safe") safe = true;
        else if (a == L"expect-plugin") expect = 1;
        else if (a == L"expect-no-plugin") expect = 0;
        else if (a == L"expect-abi12") abi12 = true;
        else if (a == L"runtime-load") g_runtimeLoad = true;
        else if (a == L"crash") g_crash = true;
        else if (a == L"chain") g_chain = true;
        else if (a == L"keys") g_keys = true;
        else if (a.rfind(L"cp=", 0) == 0) g_cpPath = a.substr(3);
        else if (a == L"widgets") g_widgets = true;
        else if (a == L"widgets-anchored") g_widgets = g_anchored = true;
        else if (a == L"layout") SetEnvironmentVariableW(L"HORIZON_TEST_LAYOUT", L"1"); // screens of layout mode
        else if (a.rfind(L"size=", 0) == 0) swscanf_s(a.c_str() + 5, L"%dx%d", &g_w, &g_h);
        else if (a.rfind(L"page=", 0) == 0) SetEnvironmentVariableW(L"HORIZON_TEST_PAGE", a.c_str() + 5);
        else shot = a;
    }
    const int r = testHost(dir, safe, expect, abi12, shot);
    printf("%s\n", r == 0 ? "host test: all passed" : "host test: FAILED");
    // exit without unloading: the host's threads keep running until the process ends, as in the game
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(r));
    return r;
}

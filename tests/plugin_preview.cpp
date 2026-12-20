// Renders one plugin's settings page (its DrawMenu) inside the host's real menu card, offscreen (hidden window,
// D3D9 HAL), and saves it as a PNG. No game, no input to any window.
//
//   plugin_preview.exe <plugin dll> <out.png> [--w 1600] [--h 900] [--scale 1.0] [--game tmnf|tmuf|eswc|sunrise|original]
//                      [--set key=value ...] [--click x,y ...] [--frames 40]
//                      [--hook "cmd" ...] [--panel <key>] [--theme stadium|exchange] [--faketmx] [--menu full|window]
//
// --hook sends a command to the plugin's HorizonClient_TestHook export after Init (fake data for a page or panel).
// --panel draws that registered panel as a widget (a window on the fake game background) instead of the menu.
// --tab <key> shows the menu page with the registered panels as tabs, that one open ("settings": the DrawMenu tab).
// --theme picks Stadium or Exchange (with --game for Exchange's colour); --faketmx answers TMX calls without the network.
//
// --set puts a value into the plugin's settings before Init. The plugin runs against stub host calls (settings in a
// map, no device, no game); pages that read game memory show their "no data" state.
#include <windows.h>

#include <d3d9.h>

#include <initguid.h>
#include <wincodec.h>

#ifdef small
#undef small
#endif
#include "backends/imgui_impl_dx9.h"
#include "backends/imgui_impl_win32.h"
#include "horizon_plugin.h"
#include "horizon_ui/ui.h"
#include "host/ui/ui_blur.h"
#include "imgui.h"
#include "../plugins/tmx-browser/tests/fake_tmx.h" // --faketmx: TMX answers without the network
#include "preview_game.h"                           // the fake game picture under the menu (Direct3D, so the blur sees it)

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace horizon::ui;

namespace {

std::map<std::string, std::string> g_settings;
std::string g_dataFolder;
std::wstring g_dataFolderW;
HorizonGameInfo g_gameInfo;
HorizonStyle g_style;
HorizonUiMetrics g_metrics;

LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

void HORIZON_CALL f_log(HorizonPluginHandle, int32_t, const char*, ...) {}
int32_t HORIZON_CALL f_get_string(HorizonPluginHandle, const char* key, const char* fallback, char* out, uint32_t size) {
    auto it = g_settings.find(key);
    const std::string v = it == g_settings.end() ? std::string(fallback) : it->second;
    if (!size) return 0;
    strncpy_s(out, size, v.c_str(), _TRUNCATE);
    return static_cast<int32_t>(strlen(out));
}
void HORIZON_CALL f_set_string(HorizonPluginHandle, const char* k, const char* v) { g_settings[k] = v; }
int32_t HORIZON_CALL f_get_int(HorizonPluginHandle, const char* k, int32_t fb) {
    auto it = g_settings.find(k);
    return it == g_settings.end() ? fb : atoi(it->second.c_str());
}
void HORIZON_CALL f_set_int(HorizonPluginHandle, const char* k, int32_t v) { g_settings[k] = std::to_string(v); }
float HORIZON_CALL f_get_float(HorizonPluginHandle, const char* k, float fb) {
    auto it = g_settings.find(k);
    return it == g_settings.end() ? fb : static_cast<float>(atof(it->second.c_str()));
}
void HORIZON_CALL f_set_float(HorizonPluginHandle, const char* k, float v) { g_settings[k] = std::to_string(v); }
const char* HORIZON_CALL f_data_folder(HorizonPluginHandle) { return g_dataFolder.c_str(); }
const wchar_t* HORIZON_CALL f_data_folder_w(HorizonPluginHandle) { return g_dataFolderW.c_str(); }
void* HORIZON_CALL f_imgui_context(void) { return ImGui::GetCurrentContext(); }
int32_t HORIZON_CALL f_imgui_version(void) { return IMGUI_VERSION_NUM; }
void HORIZON_CALL f_imgui_allocators(void** a, void** f, void** u) {
    ImGuiMemAllocFunc af;
    ImGuiMemFreeFunc ff;
    ImGui::GetAllocatorFunctions(&af, &ff, u);
    *a = reinterpret_cast<void*>(af);
    *f = reinterpret_cast<void*>(ff);
}
const HorizonStyle* HORIZON_CALL f_style(void) { return &g_style; }
const HorizonGameInfo* HORIZON_CALL f_game_info(void) { return &g_gameInfo; }
void* HORIZON_CALL f_engine_pointer(uint32_t) { return nullptr; }
int32_t HORIZON_CALL f_register_hotkey(HorizonPluginHandle, const char*, const char*, const char*, HorizonCallback, void*) { return 1; }
const char* HORIZON_CALL f_hotkey_text(HorizonPluginHandle, int32_t) { return "F10"; }
void HORIZON_CALL f_subscribe(HorizonPluginHandle, uint32_t) {}
int32_t HORIZON_CALL f_get_game_state(void) { return HORIZON_STATE_MAIN_MENU; }
int32_t HORIZON_CALL f_is_online(void) { return 0; }
int32_t HORIZON_CALL f_actions_allowed(HorizonPluginHandle) { return 1; }
void HORIZON_CALL f_run_on_game_thread(HorizonPluginHandle, HorizonCallback, void*) {}
void* HORIZON_CALL f_device(void) { return nullptr; }
void HORIZON_CALL f_set_device_callbacks(HorizonPluginHandle, const HorizonDeviceCallbacks*) {}
int32_t HORIZON_CALL f_menu_open(void) { return 1; }
void HORIZON_CALL f_request_restart_note(HorizonPluginHandle, const char*) {}
int32_t HORIZON_CALL f_reflect_offset(const char*, const char*) { return -1; }
void* HORIZON_CALL f_reflect_method(const char*, const char*) { return nullptr; }
IDirect3DDevice9* g_dev = nullptr;
// as the host does (managed pool, BGRA): thumbnails show in the preview
uint64_t HORIZON_CALL f_create_texture_rgba(HorizonPluginHandle, uint32_t w, uint32_t h, const void* rgba) {
    IDirect3DTexture9* tex = nullptr;
    if (!g_dev || FAILED(g_dev->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)) || !tex) return 0;
    D3DLOCKED_RECT lr;
    if (FAILED(tex->LockRect(0, &lr, nullptr, 0))) {
        tex->Release();
        return 0;
    }
    const unsigned char* src = static_cast<const unsigned char*>(rgba);
    for (uint32_t y = 0; y < h; y++) {
        unsigned char* row = static_cast<unsigned char*>(lr.pBits) + static_cast<size_t>(y) * static_cast<size_t>(lr.Pitch);
        for (uint32_t x = 0; x < w; x++) {
            const unsigned char* px = src + (static_cast<size_t>(y) * w + x) * 4;
            row[x * 4 + 0] = px[2];
            row[x * 4 + 1] = px[1];
            row[x * 4 + 2] = px[0];
            row[x * 4 + 3] = px[3];
        }
    }
    tex->UnlockRect(0);
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(tex));
}
void HORIZON_CALL f_release_texture(HorizonPluginHandle, uint64_t id) {
    if (id) reinterpret_cast<IDirect3DTexture9*>(static_cast<uintptr_t>(id))->Release();
}
std::map<std::string, HorizonPanelDef> g_panels;
HorizonResult HORIZON_CALL f_register_panel(HorizonPluginHandle, const HorizonPanelDef* d) {
    if (d && d->key) g_panels[d->key] = *d;
    return HORIZON_OK;
}
HorizonResult HORIZON_CALL f_play_map_file(HorizonPluginHandle, const char*, uint32_t) { return HORIZON_OK; }
HorizonResult HORIZON_CALL f_return_to_menu(HorizonPluginHandle) { return HORIZON_OK; }
HorizonResult HORIZON_CALL f_bridge_request(HorizonPluginHandle, const char*, const char*, const void*, uint32_t, HorizonBridgeCallback, void*) {
    return HORIZON_ERR_BUSY; // no launcher in the preview: the data comes from --hook
}
int32_t HORIZON_CALL f_bridge_state(void) { return HORIZON_BRIDGE_CONNECTED; }
void HORIZON_CALL f_unregister_panel(HorizonPluginHandle, const char*) {}
int32_t HORIZON_CALL f_panel_visible(HorizonPluginHandle, const char*) { return 1; }
void HORIZON_CALL f_set_host_flag(HorizonPluginHandle, uint32_t, int32_t) {}
uint32_t HORIZON_CALL f_host_flags(void) { return 0; }
const HorizonUiMetrics* HORIZON_CALL f_ui_metrics(void) { return &g_metrics; }
HorizonResult HORIZON_CALL f_open_page(HorizonPluginHandle, const char*) { return HORIZON_OK; }
void HORIZON_CALL f_notify(HorizonPluginHandle, const HorizonToast*) {}

void fillStyle() { fillHorizonStyle(g_style); }

bool savePng(IDirect3DDevice9* dev, const wchar_t* path) {
    IDirect3DSurface9* back = nullptr;
    IDirect3DSurface9* sys = nullptr;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back))) return false;
    D3DSURFACE_DESC desc;
    back->GetDesc(&desc);
    bool ok = false;
    if (SUCCEEDED(dev->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &sys, nullptr)) &&
        SUCCEEDED(dev->GetRenderTargetData(back, sys))) {
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
            std::vector<BYTE> rgb(static_cast<size_t>(desc.Width) * desc.Height * 3);
            for (UINT y = 0; y < desc.Height; ++y) {
                const BYTE* src = static_cast<const BYTE*>(lr.pBits) + static_cast<size_t>(y) * static_cast<size_t>(lr.Pitch);
                BYTE* dst = &rgb[static_cast<size_t>(y) * desc.Width * 3];
                for (UINT x = 0; x < desc.Width; ++x) {
                    dst[x * 3 + 0] = src[x * 4 + 0];
                    dst[x * 3 + 1] = src[x * 4 + 1];
                    dst[x * 3 + 2] = src[x * 4 + 2];
                }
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
                    if (SUCCEEDED(frame->WritePixels(desc.Height, desc.Width * 3, static_cast<UINT>(rgb.size()), rgb.data())) &&
                        SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit()))
                        ok = true;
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

template <typename T> T proc(HMODULE m, const char* name) { return reinterpret_cast<T>(GetProcAddress(m, name)); }

HorizonPlugin_DrawMenuFn g_draw = nullptr;
std::string g_id;

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::printf("usage: plugin_preview <dll> <out.png> [--w n] [--h n] [--scale f] [--game g] [--set k=v]... [--frames n]\n");
        return 1;
    }
    const char* dll = argv[1];
    std::string out = argv[2];
    int W = 1600, H = 900, frames = 40;
    float sc = 1.0f;
    std::vector<ImVec2> clicks; // --click x,y: a left click (own offscreen window only), one every 8 frames from frame 10
    std::string game = "tmnf", panelKey, themeName = "stadium";
    bool fakeTmx = false;
    std::string tabKey, menuArg;
    ImVec2 at(-1.0f, -1.0f); // --at x,y: where a --panel widget goes (pixels), else its default place
    std::vector<std::string> hooks;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--w") W = atoi(next().c_str());
        else if (a == "--h") H = atoi(next().c_str());
        else if (a == "--scale") sc = static_cast<float>(atof(next().c_str()));
        else if (a == "--game") game = next();
        else if (a == "--theme") themeName = next();
        else if (a == "--faketmx") fakeTmx = true;
        else if (a == "--frames") frames = atoi(next().c_str());
        else if (a == "--panel") panelKey = next();
        else if (a == "--tab") tabKey = next();
        else if (a == "--menu") menuArg = next(); // full | window (default: the theme's own)
        else if (a == "--at") std::sscanf(next().c_str(), "%f,%f", &at.x, &at.y);
        else if (a == "--hook") hooks.push_back(next());
        else if (a == "--click") {
            float cx = 0, cy = 0;
            if (std::sscanf(next().c_str(), "%f,%f", &cx, &cy) == 2) clicks.push_back(ImVec2(cx, cy));
        } else if (a == "--set") {
            const std::string kv = next();
            const size_t e = kv.find('=');
            if (e != std::string::npos) g_settings[kv.substr(0, e)] = kv.substr(e + 1);
        }
    }
    if (frames < 24 + 8 * static_cast<int>(clicks.size())) frames = 24 + 8 * static_cast<int>(clicks.size());
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    HMODULE mod = LoadLibraryA(dll);
    if (!mod) { std::printf("LoadLibrary failed (%lu)\n", GetLastError()); return 2; }
    auto info = proc<HorizonPlugin_InfoFn>(mod, HORIZON_EXPORT_INFO);
    auto init = proc<HorizonPlugin_InitFn>(mod, HORIZON_EXPORT_INIT);
    g_draw = proc<HorizonPlugin_DrawMenuFn>(mod, HORIZON_EXPORT_DRAW_MENU);
    if (!info || !init || (!g_draw && tabKey.empty())) { std::printf("missing exports\n"); return 2; }
    const HorizonPluginInfo* pi = info();
    g_id = pi->id;

    WNDCLASSEXW wc = {sizeof(wc), CS_CLASSDC, wndProc, 0, 0, GetModuleHandleW(nullptr), nullptr, nullptr, nullptr, nullptr,
                      L"HorizonPluginPreview", nullptr};
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"plugin preview", WS_POPUP, 0, 0, W, H, nullptr, nullptr, wc.hInstance, nullptr);
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!hwnd || !d3d) return 3;
    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferWidth = static_cast<UINT>(W);
    pp.BackBufferHeight = static_cast<UINT>(H);
    pp.hDeviceWindow = hwnd;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    IDirect3DDevice9* dev = nullptr;
    HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
    if (FAILED(hr)) hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
    if (FAILED(hr)) return 4;
    g_dev = dev;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    setIconFontFile("ui-core/fonts/lucide-subset.ttf");
    setFontFolder("ui-core/fonts");
    {
        const unsigned bit = game == "eswc" ? HORIZON_GAME_ESWC : game == "sunrise" ? HORIZON_GAME_SUNRISE : game == "original" ? HORIZON_GAME_ORIGINAL
                           : game == "tmuf" ? HORIZON_GAME_TMUF : HORIZON_GAME_TMNF;
        setTheme(themeName == "exchange" ? kThemeExchange : themeName == "classic" ? kThemeClassic : kThemeStadium, bit);
    }
    loadFonts(sc);
    applyStyle(sc);
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX9_Init(dev);

    g_gameInfo = {};
    g_gameInfo.size = sizeof(g_gameInfo);
    g_gameInfo.exe_base = 0x400000;
    g_gameInfo.language = "en";
    g_gameInfo.game_folder = "C:\\fake\\";
    g_gameInfo.user_folder = "";
    g_gameInfo.host_version = "0.0.0-preview";
    g_gameInfo.loader = 2;
    g_gameInfo.exe_sha256 = "1111111111111111111111111111111111111111111111111111111111111111";
    if (game == "eswc") { g_gameInfo.game = HORIZON_GAME_ESWC; g_gameInfo.game_name = "TrackMania Nations ESWC"; }
    else if (game == "sunrise") { g_gameInfo.game = HORIZON_GAME_SUNRISE; g_gameInfo.game_name = "TrackMania Sunrise"; }
    else if (game == "original") { g_gameInfo.game = HORIZON_GAME_ORIGINAL; g_gameInfo.game_name = "TrackMania Original"; }
    else if (game == "tmuf") { g_gameInfo.game = HORIZON_GAME_TMUF; g_gameInfo.game_name = "TrackMania United Forever"; }
    else { g_gameInfo.game = HORIZON_GAME_TMNF; g_gameInfo.game_name = "TrackMania Nations Forever"; }
    g_gameInfo.exe_version = "fake";

    g_dataFolder = std::string("build\\test\\preview-data\\") + g_id + "\\";
    for (size_t i = 0; i < g_dataFolder.size(); ++i)
        if (g_dataFolder[i] == '\\') CreateDirectoryA(g_dataFolder.substr(0, i).c_str(), nullptr);
    g_dataFolderW.assign(g_dataFolder.begin(), g_dataFolder.end());
    fillStyle();

    HorizonHostApi host = {};
    host.abi = HORIZON_ABI;
    host.size = sizeof(host);
    host.abi_minor = HORIZON_ABI_MINOR;
    host.plugin = reinterpret_cast<HorizonPluginHandle>(static_cast<uintptr_t>(0x1234));
    host.log = f_log; host.get_string = f_get_string; host.set_string = f_set_string;
    host.get_int = f_get_int; host.set_int = f_set_int; host.get_float = f_get_float; host.set_float = f_set_float;
    host.data_folder = f_data_folder; host.data_folder_w = f_data_folder_w;
    host.imgui_context = f_imgui_context; host.imgui_version = f_imgui_version; host.imgui_allocators = f_imgui_allocators;
    host.style = f_style; host.game_info = f_game_info; host.engine_pointer = f_engine_pointer;
    host.register_hotkey = f_register_hotkey; host.hotkey_text = f_hotkey_text; host.subscribe = f_subscribe;
    host.get_game_state = f_get_game_state; host.is_online = f_is_online; host.actions_allowed = f_actions_allowed;
    host.run_on_game_thread = f_run_on_game_thread; host.device = f_device; host.set_device_callbacks = f_set_device_callbacks;
    host.menu_open = f_menu_open; host.request_restart_note = f_request_restart_note;
    host.reflect_offset = f_reflect_offset; host.reflect_method = f_reflect_method;
    host.create_texture_rgba = f_create_texture_rgba; host.release_texture = f_release_texture;
    host.register_panel = f_register_panel; host.unregister_panel = f_unregister_panel; host.panel_visible = f_panel_visible;
    host.set_host_flag = f_set_host_flag; host.host_flags = f_host_flags; host.open_page = f_open_page;
    host.notify = f_notify; host.ui_metrics = f_ui_metrics;
    host.play_map_file = f_play_map_file; host.return_to_menu = f_return_to_menu;
    host.bridge_request = f_bridge_request; host.bridge_state = f_bridge_state;
    g_metrics = {sizeof(g_metrics), sc, 1.0f, static_cast<float>(W), static_cast<float>(H), static_cast<float>(W) * 0.8f,
                 static_cast<float>(H) * 0.8f, 0.0f, 0.0f};

    const int32_t r = init(&host);
    std::printf("Init returned %d\n", r);
    if (r != 0) return 5;

    typedef int32_t(__cdecl * TestHookFn)(const char*, char*, int32_t);
    TestHookFn hook = reinterpret_cast<TestHookFn>(GetProcAddress(mod, "HorizonClient_TestHook"));
    if (fakeTmx) {
        auto testNet = reinterpret_cast<faketmx::TestNetFn>(GetProcAddress(mod, "HorizonClient_TestNet"));
        if (testNet) testNet(&faketmx::fetch, &faketmx::link);
        else std::printf("--faketmx: the plugin has no HorizonClient_TestNet\n");
    }
    for (const std::string& h : hooks) {
        char reply[256] = "";
        const int32_t n = hook ? hook(h.c_str(), reply, sizeof(reply)) : -2;
        std::printf("hook \"%s\" -> %d %s\n", h.c_str(), n, reply);
    }
    const HorizonPanelDef* panel = nullptr;
    if (!panelKey.empty()) {
        auto it = g_panels.find(panelKey);
        if (it == g_panels.end()) { std::printf("no panel %s\n", panelKey.c_str()); return 7; }
        panel = &it->second;
    }

    Model model;
    model.hostVersion = "0.3.0";
    model.gameName = g_gameInfo.game_name;
    model.exeVersion = "TMLoader 2.12.0";
    model.profileName = "preview";
    model.menuKey = "Insert";
    model.bridgeState = 3;
    model.theme = theme();
    model.menuModeSetting = menuArg == "full" ? kMenuFullscreen : menuArg == "window" ? kMenuWindow : kMenuByTheme;
    model.menuFullscreen = menuFullscreen(model.menuModeSetting, model.theme);
    model.blur = true;
    PluginView pv;
    pv.id = g_id;
    pv.name = pi->name;
    pv.version = pi->version;
    pv.author = pi->author;
    pv.description = pi->description;
    pv.status = PluginStatus::On;
    pv.enabled = true;
    pv.hasMenu = g_draw != nullptr; // a module with panels only (TMX Browser) has no Settings tab
    pv.liveToggle = true;
    // --tab <key>: the menu page with the plugin's panels as tabs (as the host shows them), that tab open
    if (!tabKey.empty()) {
        for (const auto& kv : g_panels) {
            PanelView v;
            v.key = kv.first;
            v.title = kv.second.title ? kv.second.title : kv.first;
            v.label = v.title;
            v.hud = (kv.second.flags & HORIZON_PANEL_HUD) != 0;
            pv.panels.push_back(v);
        }
    }
    model.plugins.push_back(pv);
    Actions actions;
    actions.drawPluginPage = [](const std::string&) {
        if (g_draw) g_draw();
    };
    actions.drawPanelTab = [](const std::string&, const std::string& key) {
        auto it = g_panels.find(key);
        if (it != g_panels.end() && it->second.draw) it->second.draw(it->second.user);
    };
    showPluginPage(g_id);
    if (!tabKey.empty()) selectPanelTab(g_id, tabKey == "settings" ? std::string() : tabKey);

    bool menuOpen = true;
    int rc = 0;
    for (int f = 0; f < frames; ++f) {
        ImGui_ImplDX9_NewFrame();
        ImGui_ImplWin32_NewFrame();
        io.DisplaySize = ImVec2(static_cast<float>(W), static_cast<float>(H));
        io.DeltaTime = 1.0f / 30.0f;
        {
            // click k: move at frame 10+8k, press at +2, release at +4, away at +6
            bool placed = false;
            for (size_t k = 0; k < clicks.size(); ++k) {
                const int f0 = 10 + 8 * static_cast<int>(k);
                if (f >= f0 && f <= f0 + 5) {
                    io.AddMousePosEvent(clicks[k].x, clicks[k].y);
                    if (f == f0 + 2) io.AddMouseButtonEvent(0, true);
                    if (f == f0 + 4) io.AddMouseButtonEvent(0, false);
                    placed = true;
                }
            }
            if (!placed) io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        }
        ImGui::NewFrame();
        model.blurTex = blurTexture(); // the last frame's blurred game (filled again below, before the menu is drawn)
        if (panel) {
            // a widget on the screen: its window as the host draws it (frame, auto size), at its default place
            ImGui::SetNextWindowPos(at.x >= 0.0f ? at : ImVec2(panel->default_x * W, panel->default_y * H));
            const bool square = (panel->flags & HORIZON_PANEL_SQUARE) != 0;
            // as the host draws a widget: the theme's widget box at the default widget background (65 %) and corners
            const bool hud = (panel->flags & HORIZON_PANEL_HUD) != 0;
            if (hud) {
                ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(g_style.widget_bg.r, g_style.widget_bg.g, g_style.widget_bg.b, 1.0f));
                ImGui::SetNextWindowBgAlpha(g_style.widget_bg.a);
            }
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, hud ? g_style.radius_widget : ImGui::GetStyle().WindowRounding);
            if (square) ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
            // a menu page has a size of its own (default_w/h of the screen), a widget fits its content
            const bool sized = (panel->flags & HORIZON_PANEL_MENU_PAGE) && panel->default_w > 0.0f && panel->default_h > 0.0f;
            if (sized) ImGui::SetNextWindowSize(ImVec2(panel->default_w * W, panel->default_h * H));
            // HORIZON_PANEL_NO_BACKGROUND: no box at all, as the host draws it
            const bool bareWidget = hud && (panel->flags & HORIZON_PANEL_NO_BACKGROUND) != 0;
            ImGui::Begin("##panel", nullptr, (sized ? 0 : ImGuiWindowFlags_AlwaysAutoResize) | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar |
                                                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                                 (bareWidget ? ImGuiWindowFlags_NoBackground : 0));
            ImGui::PopStyleVar(square ? 2 : 1);
            if (hud) ImGui::PopStyleColor();
            if (panel->draw) panel->draw(panel->user);
            ImGui::End();
        } else {
            drawMenu(model, actions, &menuOpen);
        }
        ImGui::EndFrame();
        ImGui::Render();
        dev->SetRenderState(D3DRS_ZENABLE, FALSE);
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0);
        preview::drawFakeGame(dev, static_cast<float>(W), static_cast<float>(H));
        if (!panel && !blurUpdate(dev) && f == 0) std::printf("no blur on this device\n");
        if (SUCCEEDED(dev->BeginScene())) {
            ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
            dev->EndScene();
        }
        if (f == frames - 1) {
            const std::wstring wp(out.begin(), out.end());
            if (savePng(dev, wp.c_str())) std::printf("saved %s\n", out.c_str());
            else { std::printf("FAILED %s\n", out.c_str()); rc = 6; }
        }
        dev->Present(nullptr, nullptr, nullptr, nullptr);
    }
    // no Shutdown / FreeLibrary: the plugin's threads and hooks die with the process
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(rc));
    return rc;
}

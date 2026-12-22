// Renders the Horizon menu shell offscreen (hidden window, D3D9 HAL) and saves screens\ui-<scene>.png.
// "ui_preview.exe sizes <tag>": the menu in six window sizes (640x480 .. 2560x1440) with the scale a 1440p
// screen and 90 % text give, fitted like the host does; screens\fit-<tag>-<w>x<h>-<list|page>.png.
// Built with /DPREVIEW_BEFORE against older ui code, the same scenes show the menu without the fit.
// "--theme stadium|exchange" and "--game tmnf|tmuf|eswc|sunrise|original" pick the look; "--tag x" names the files
// screens\ui-<scene>-x.png. "--menu full|window" picks the menu layout (default: the theme's own).
#include <windows.h>

#include <d3d9.h>

#include <initguid.h>
#include <wincodec.h>

#ifdef small
#undef small // rpcndr.h: would break Fonts::small in ui.h
#endif
#include "backends/imgui_impl_dx9.h"
#include "backends/imgui_impl_win32.h"
#include "horizon_ui/ui.h"
#include "host/ui/ui_blur.h"
#include "imgui.h"
#include "horizon_ui/ui_common.h" // ckui: the fake module page uses the plugins' rows
#include "preview_game.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace horizon::ui;

namespace {

const int kWidth = 1600, kHeight = 900;
float g_scale = 0.0f; // --scale S: the UI scale (0: from the height)
int g_w = kWidth, g_h = kHeight; // --res WxH (the UI scale follows the height: 1080 -> 1.0, 1440 -> 1.33; 900 stays 1.0)
std::string g_bgArg;             // --bg light|medium|dark

LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    return DefWindowProcW(h, m, w, l);
}

struct Preview {
    Model model;
    Actions actions;
    int captureHandle = 0;
    float sliderValue = 0.6f;
    bool checkA = true, checkB = false;
    int combo = 1;
    int naming = 0;
};
Preview P;

unsigned gameBit(const std::string& g) {
    if (g == "tmuf") return HORIZON_GAME_TMUF;
    if (g == "eswc") return HORIZON_GAME_ESWC;
    if (g == "sunrise") return HORIZON_GAME_SUNRISE;
    if (g == "original") return HORIZON_GAME_ORIGINAL;
    return HORIZON_GAME_TMNF;
}
const char* gameName(const std::string& g) {
    if (g == "tmuf") return "TrackMania United Forever";
    if (g == "eswc") return "TrackMania Nations ESWC";
    if (g == "sunrise") return "TrackMania Sunrise";
    if (g == "original") return "TrackMania Original";
    return "TrackMania Nations Forever";
}
std::string g_game = "eswc";
std::string g_menuArg; // --menu full | window

// A host table for the fake module page: only style() (the rows read the theme from it).
const HorizonStyle* HORIZON_CALL fakeStyle(void) { return uiStyle(); }
HorizonHostApi* fakeHost() {
    static HorizonHostApi h = {};
    h.abi = HORIZON_ABI;
    h.size = sizeof(h);
    h.abi_minor = 3; // no ui_metrics: the rows take the content region
    h.style = fakeStyle;
    return &h;
}

void fillModel() {
    P.model = Model();
    Model& m = P.model;
    m.hostVersion = "0.1.0";
    m.gameName = gameName(g_game);
    m.exeVersion = "0.1.7.9 (unofficial 1.80)";
    m.profileName = "tmnf-solo";
    m.menuKey = "Insert";
    m.logPath = "C:\\Users\\player\\Documents\\TrackMania\\horizon\\logs\\2026-11-11_21-04-03.log";
    m.gameState = "Main menu";
    m.online = false;
    m.notes = {"Changes apply after a restart: TM Vibrant Shaders"};
    m.menuHotkey = 1;
    m.barEnabled = true;
    m.onlineFix = 1;
    m.menuKeySuggestions = {"Insert", "F2", "#", "+", "Ctrl+Tab"};
    m.otherMods = {
        {"TM Vibrant Shaders", "1.5.0", "d3d9.dll", "d3d9 proxy", "F5-F8, F12 (menu F8)", "Keeps its own Direct3D hook."},
        {"CenterSpeed", "", "CenterSpeed.dll", "TMLoader mod", "", ""},
        {"dinput8.chain.dll", "", "dinput8.chain.dll", "dinput8 chain", "", "ESWC Autosave loader 1.2"},
    };
    auto add = [&](const char* id, const char* name, const char* ver, const char* author, const char* desc,
                   PluginStatus st, bool enabled, bool menu, bool live, const char* text) {
        PluginView p;
        p.id = id;
        p.name = name;
        p.version = ver;
        p.author = author;
        p.description = desc;
        p.status = st;
        p.enabled = enabled;
        p.hasMenu = menu;
        p.liveToggle = live;
        p.statusText = text;
        m.plugins.push_back(p);
    };
    add("eswc-autosave", "ESWC Autosave", "1.2.0", "cheatoskar", "Saves every finished run as a replay, named with map and time, so nothing is lost.",
        PluginStatus::On, true, true, true, "");
    add("legacy-randomizer", "Legacy Randomizer", "0.9.1", "cheatoskar", "Picks a random map from your list.", PluginStatus::On, true,
        false, true, "");
    add("tm-vibrant-shaders", "TM Vibrant Shaders", "1.4.2", "TM Horizon",
        "Better light, bloom and colour grading for the old engine, with presets for day and night maps.",
        PluginStatus::NeedsRestart, true, true, false, "Switched, takes effect after a restart");
    add("clips", "Clips", "0.3.0", "someone", "Records the last 30 seconds on a hotkey.", PluginStatus::Off, false, true, true, "");
    add("broken-mod", "Broken Mod", "0.0.1", "unknown", "Does something it cannot do.", PluginStatus::Failed, true, false,
        false, "Init returned 3");
    add("ghost-viewer", "Ghost Viewer", "2.0.0", "ghosts.io", "Shows the best ghosts of a map while you drive.",
        PluginStatus::Blocked, true, true, true, "solo only: off while online");

    auto hk = [&](int h, const char* owner, const char* ownerName, const char* name, const char* key, const char* conflict) {
        HotkeyView v;
        v.handle = h;
        v.ownerId = owner;
        v.ownerName = ownerName;
        v.name = name;
        v.key = key;
        v.conflict = conflict;
        m.hotkeys.push_back(v);
    };
    hk(1, "host", "Horizon", "Open menu", "Insert", "");
    hk(2, "eswc-autosave", "ESWC Autosave", "Save replay now", "F9", "");
    hk(3, "tm-vibrant-shaders", "TM Vibrant Shaders", "Next preset", "F6", "also Legacy Randomizer (F6)");
    hk(4, "legacy-randomizer", "Legacy Randomizer", "Random map", "F6", "also TM Vibrant Shaders (F5-F8, F12)");
    hk(5, "clips", "Clips", "Save clip", "", "");
    hk(6, "tm-vibrant-shaders", "TM Vibrant Shaders", "Toggle shaders", "F5", "");

    static std::vector<LogLine> log;
    log.clear();
    const char* msgs[] = {"host: started, profile tmnf-solo", "plugin eswc-autosave: init ok", "plugin clips: switched off",
                          "hooks: Present installed", "map loaded: A01-Race", "SAVED C:\\replays\\A01_0-23.456.Replay.Gbx",
                          "net: login ok", "shader preset 'Night' applied"};
    for (int i = 0; i < 40; ++i) {
        LogLine l;
        l.level = i % 7 == 3 ? 2 : (i % 11 == 5 ? 3 : (i % 4 == 0 ? 0 : 1));
        char stamp[64];
        std::snprintf(stamp, sizeof(stamp), "21:04:%02d.%03d  ", 10 + i / 3, (i * 137) % 1000);
        l.text = std::string(stamp) + "[" + (i % 2 ? "host" : "eswc-autosave") + "] " + msgs[i % 8];
        if (l.level == 2) l.text += " (slow: 41 ms)";
        if (l.level == 3) l.text += " FAILED: error 0x80004005";
        log.push_back(l);
    }
    m.log = &log;

    P.actions.setPluginEnabled = [](const std::string& id, bool on) {
        for (PluginView& p : P.model.plugins) {
            if (p.id == id) p.enabled = on;
        }
    };
    P.actions.drawPluginPage = [](const std::string&) {
        // a module page as the plugins draw theirs (ckui rows)
        HorizonHostApi* h = fakeHost();
        ck::sectionHeading(h, "Saving", true);
        static const char* const folders[3] = {"Documents\\TrackMania\\Replays", "Desktop", "Custom..."};
        if (ck::comboRowBegin(h, "Save folder", folders[P.combo], nullptr, nullptr, true, 260.0f)) {
            for (int i = 0; i < 3; i++)
                if (ImGui::Selectable(folders[i], P.combo == i)) P.combo = i;
            ck::comboRowEnd(h);
        }
        static const char* const names[3] = {"Map and time", "Time first", "Date"};
        ck::comboRow(h, "File name", &P.naming, names, 3);
        ck::switchRow(h, "Personal bests only", &P.checkA, "Saves a run only when it beats your best.");
        ck::switchRow(h, "Message after saving", &P.checkB);
        ck::sectionHeading(h, "Cleanup");
        ck::sliderFloatRow(h, "Keep at most", &P.sliderValue, 0.0f, 1.0f, "%.2f");
        ck::buttonRow(h, "Replays", "Open folder");
    };
    P.actions.beginKeyCapture = [](int h) { P.captureHandle = h; };
    P.actions.pollKeyCapture = [](int, std::string&) { return false; };
    P.actions.rebindHotkey = [](int, const std::string&) { return true; };
    P.actions.openLogFolder = [] {};
    P.actions.openLauncher = [] {};
    P.actions.closeMenu = [] {};
    P.actions.setBlur = [](bool on) { P.model.blur = on; };
    P.actions.setMenuMode = [](int mode) { P.model.menuFullscreen = mode == kMenuFullscreen; };
    P.actions.setTheme = [](int) {};
    m.theme = theme();
    m.background = background();
    P.actions.setBackground = [](int level) {
        setBackground(level);
        P.model.background = level;
    };
    m.menuModeSetting = g_menuArg == "full" ? kMenuFullscreen : g_menuArg == "window" ? kMenuWindow : kMenuByTheme;
    m.menuFullscreen = menuFullscreen(m.menuModeSetting, m.theme);
    m.blur = true;
}


// ---- PNG output --------------------------------------------------------------------------------------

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
                if (SUCCEEDED(factory->CreateStream(&stream)) &&
                    SUCCEEDED(stream->InitializeFromFilename(path, GENERIC_WRITE)) &&
                    SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
                    SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache)) &&
                    SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
                    SUCCEEDED(frame->SetSize(desc.Width, desc.Height))) {
                    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
                    frame->SetPixelFormat(&fmt);
                    if (SUCCEEDED(frame->WritePixels(desc.Height, desc.Width * 3, static_cast<UINT>(rgb.size()), rgb.data())) &&
                        SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit())) {
                        ok = true;
                    }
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

// ---- mod icons -----------------------------------------------------------------------------------------

// A PNG as a texture (WIC decodes it), for the icons the host loads from the plugin folders; 0 when the file is missing.
unsigned long long loadIcon(IDirect3DDevice9* dev, const wchar_t* path) {
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) return 0;
    IWICImagingFactory* factory = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    IDirect3DTexture9* tex = nullptr;
    UINT w = 0, h = 0;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
        SUCCEEDED(factory->CreateDecoderFromFilename(path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(factory->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(conv->GetSize(&w, &h)) && w > 0 && h > 0 &&
        SUCCEEDED(dev->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr))) {
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(tex->LockRect(0, &lr, nullptr, 0))) {
            conv->CopyPixels(nullptr, static_cast<UINT>(lr.Pitch), static_cast<UINT>(lr.Pitch) * h, static_cast<BYTE*>(lr.pBits));
            tex->UnlockRect(0);
        }
    }
    if (conv) conv->Release();
    if (frame) frame->Release();
    if (dec) dec->Release();
    if (factory) factory->Release();
    return reinterpret_cast<unsigned long long>(tex);
}
std::vector<IDirect3DTexture9*> g_iconTex;
void loadIcons(IDirect3DDevice9* dev) {
    const struct {
        const char* key;
        const wchar_t* file;
    } icons[] = {{"eswc-autosave", L"plugins\\eswc-autosave\\icon.png"},
                 {"tm-vibrant-shaders", L"assets\\mods\\tm-vibrant-shaders.png"},
                 {"other:TM Vibrant Shaders", L"assets\\mods\\tm-vibrant-shaders.png"},
                 {"other:CenterSpeed", L"assets\\mods\\centerspeed.png"}};
    for (const auto& ic : icons) {
        const unsigned long long t = loadIcon(dev, ic.file);
        setIcon(ic.key, t);
        if (t) g_iconTex.push_back(reinterpret_cast<IDirect3DTexture9*>(t));
    }
}

// ---- scenes ------------------------------------------------------------------------------------------

struct Scene {
    const char* name;
    bool menu;      // menu open
    bool bar;       // bar active (pointer at the top)
    ImVec2 mouse;
    ImVec2 click;   // (-1,-1) none
    void (*setup)();
};

// The game's own HUD text (the picture itself is drawn with Direct3D: preview_game.h).
void gameBackground() {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 d = ImGui::GetIO().DisplaySize;
    dl->AddText(ImVec2(d.x - 220.0f, d.y - 70.0f), IM_COL32(255, 255, 255, 255), "287 km/h");
}
// Each frame: the fake game, then (menu open) its blur, then the ImGui frame.
void renderFrame(IDirect3DDevice9* dev, bool blur) {
    dev->SetRenderState(D3DRS_ZENABLE, FALSE);
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0);
    const ImVec2 d = ImGui::GetIO().DisplaySize;
    preview::drawFakeGame(dev, d.x, d.y);
    if (blur) blurUpdate(dev);
    if (SUCCEEDED(dev->BeginScene())) {
        ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
        dev->EndScene();
    }
}

void setupPlugin() { fillModel(); showPluginPage("eswc-autosave"); }
void setupGeneral() { fillModel(); showPage("general"); }
void setupHotkeys() { fillModel(); showPage("hotkeys"); }
void setupLog() { fillModel(); showPage("log"); }
void setupAbout() { fillModel(); showPage("about"); }
void setupOther() { fillModel(); showPage("other:d3d9.dll"); }
void setupEmpty() {
    fillModel();
    P.model.plugins.clear();
    P.model.safeMode = true;
    showPage("mods");
}
void setupNone() { fillModel(); }
void setupWelcome() {
    fillModel();
    P.model.welcome = true;
}
void setupMods() { fillModel(); showPage("mods"); }

// The menu in the window sizes players use, at the scale the host would pick (1440p screen, text 90 %).
int runSizes(const char* tag) {
    const int sizes[][2] = {{640, 480}, {800, 600}, {1024, 768}, {1280, 720}, {1920, 1080}, {2560, 1440}};
    const float base = 1440.0f / 1080.0f;
    const int contentPct = 90, menuPct = 80;
    WNDCLASSEXW wc = {sizeof(wc), CS_CLASSDC, wndProc, 0, 0, GetModuleHandleW(nullptr), nullptr, nullptr, nullptr, nullptr,
                      L"HorizonUiSizes", nullptr};
    RegisterClassExW(&wc);
    int failed = 0;
    for (const auto& sz : sizes) {
        const int w = sz[0], h = sz[1];
        HWND hwnd = CreateWindowW(wc.lpszClassName, L"ui sizes", WS_POPUP, 0, 0, w, h, nullptr, nullptr, wc.hInstance, nullptr);
        IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
        if (!hwnd || !d3d) return 3;
        D3DPRESENT_PARAMETERS pp = {};
        pp.Windowed = TRUE;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.BackBufferFormat = D3DFMT_X8R8G8B8;
        pp.BackBufferWidth = static_cast<UINT>(w);
        pp.BackBufferHeight = static_cast<UINT>(h);
        pp.hDeviceWindow = hwnd;
        pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
        IDirect3DDevice9* dev = nullptr;
        HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
        if (FAILED(hr)) hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
        if (FAILED(hr)) return 4;
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        const float user = base * static_cast<float>(contentPct) / 100.0f;
#ifdef PREVIEW_BEFORE
        const float s = user;
#else
        const float s = fitScale(user, static_cast<float>(w), static_cast<float>(h), menuPct);
#endif
        setIconFontFile("ui-core/fonts/lucide-subset.ttf");
        loadFonts(s);
        applyStyle(s);
        ImGui_ImplWin32_Init(hwnd);
        ImGui_ImplDX9_Init(dev);
        for (int scene = 0; scene < 2; ++scene) {
            fillModel();
            Model& m = P.model;
            m.hostVersion = "0.3.0";
            m.gameName = "TrackMania Forever (TMLoader)";
            m.exeVersion = "TMLoader 2.12.0";
            m.bridgeState = 3;
            m.menuSizePct = menuPct;
            m.contentPct = contentPct;
            if (scene == 0) showPage("mods");
            else showPluginPage("eswc-autosave");
            bool menuOpen = true;
            for (int f = 0; f < 30; ++f) {
                ImGui_ImplDX9_NewFrame();
                ImGui_ImplWin32_NewFrame();
                io.DisplaySize = ImVec2(static_cast<float>(w), static_cast<float>(h));
                io.DeltaTime = 1.0f / 30.0f;
                io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
                ImGui::NewFrame();
                gameBackground();
                P.model.blurTex = blurTexture();
                drawMenu(P.model, P.actions, &menuOpen);
                ImGui::EndFrame();
                ImGui::Render();
                renderFrame(dev, true);
                if (f == 29) {
                    wchar_t path[260];
                    swprintf(path, 260, L"screens\\fit-%hs-%dx%d-%ls.png", tag, w, h, scene == 0 ? L"list" : L"page");
                    if (savePng(dev, path)) std::printf("saved %ls (scale %.2f)\n", path, s);
                    else { std::printf("FAILED %ls\n", path); ++failed; }
                }
                dev->Present(nullptr, nullptr, nullptr, nullptr);
            }
        }
        blurRelease();
        ImGui_ImplDX9_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        dev->Release();
        d3d->Release();
        DestroyWindow(hwnd);
    }
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return failed;
}

} // namespace

int main(int argc, char** argv) {
    std::string themeArg = "stadium", tag;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--theme") == 0) themeArg = argv[++i];
        else if (std::strcmp(argv[i], "--game") == 0) g_game = argv[++i];
        else if (std::strcmp(argv[i], "--tag") == 0) tag = argv[++i];
        else if (std::strcmp(argv[i], "--menu") == 0) g_menuArg = argv[++i];
        else if (std::strcmp(argv[i], "--bg") == 0) g_bgArg = argv[++i];
        else if (std::strcmp(argv[i], "--res") == 0) std::sscanf(argv[++i], "%dx%d", &g_w, &g_h);
        else if (std::strcmp(argv[i], "--scale") == 0) g_scale = static_cast<float>(std::atof(argv[++i]));
    }
    setBackground(g_bgArg == "light" ? kBackgroundLight : g_bgArg == "dark" ? kBackgroundDark : kBackgroundMedium);
    setTheme(themeArg == "exchange" ? kThemeExchange : themeArg == "classic" ? kThemeClassic : kThemeStadium, gameBit(g_game));
    setFontFolder("ui-core\\fonts");
    if (argc >= 2 && std::strcmp(argv[1], "sizes") == 0) {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        CreateDirectoryW(L"screens", nullptr);
        return runSizes(argc >= 3 ? argv[2] : "now");
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WNDCLASSEXW wc = {sizeof(wc), CS_CLASSDC, wndProc, 0, 0, GetModuleHandleW(nullptr), nullptr, nullptr, nullptr, nullptr,
                      L"HorizonUiPreview", nullptr};
    RegisterClassExW(&wc);
    RECT rc = {0, 0, g_w, g_h};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"ui preview", WS_OVERLAPPEDWINDOW, 0, 0, rc.right - rc.left,
                              rc.bottom - rc.top, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) return 2;

    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) return 3;
    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferWidth = static_cast<UINT>(g_w);
    pp.BackBufferHeight = static_cast<UINT>(g_h);
    pp.hDeviceWindow = hwnd;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    IDirect3DDevice9* dev = nullptr;
    HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
    if (FAILED(hr)) hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
    if (FAILED(hr)) {
        std::printf("no HAL device (0x%08lx)\n", static_cast<unsigned long>(hr));
        return 4;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    const float scale = g_scale > 0.0f ? g_scale : g_h > 1080 ? static_cast<float>(g_h) / 1080.0f : 1.0f;
    setIconFontFile("ui-core/fonts/lucide-subset.ttf");
    loadFonts(scale);
    applyStyle(scale);
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX9_Init(dev);
    loadIcons(dev);

    CreateDirectoryW(L"screens", nullptr);

    const Scene scenes[] = {
        {"plugin", true, false, {330, 330}, {-1, -1}, setupPlugin},
        {"general", true, false, {10, 10}, {-1, -1}, setupGeneral},
        {"hotkeys", true, false, {900, 395}, {900, 395}, setupHotkeys},
        {"log", true, false, {10, 10}, {-1, -1}, setupLog},
        {"about", true, false, {10, 10}, {-1, -1}, setupAbout},
        {"other", true, false, {10, 10}, {-1, -1}, setupOther},
        {"empty", true, false, {10, 10}, {-1, -1}, setupEmpty},
        {"mods", true, false, {10, 10}, {-1, -1}, setupMods},
        {"welcome", true, false, {10, 10}, {-1, -1}, setupWelcome},
        {"bar", false, true, {800, 6}, {-1, -1}, setupNone},
        {"bar-tooltip", false, true, {679, 26}, {-1, -1}, setupNone},
    };
    int failed = 0;
    for (const Scene& sc : scenes) {
        sc.setup();
        P.captureHandle = 0;
        bool menuOpen = false;
        bool openMenu = false;
        if (sc.menu) menuOpen = true;
        bool menuWasOpen = false;
        (void)menuWasOpen;
        const int frames = 40;
        for (int f = 0; f < frames; ++f) {
            ImGui_ImplDX9_NewFrame();
            ImGui_ImplWin32_NewFrame();
            io.DisplaySize = ImVec2(static_cast<float>(g_w), static_cast<float>(g_h)); // a window bigger than the screen
            io.DeltaTime = 1.0f / 30.0f;
            io.AddMousePosEvent(sc.mouse.x, sc.mouse.y);
            if (sc.click.x >= 0.0f) {
                if (f == 25) io.AddMouseButtonEvent(0, true);
                if (f == 27) io.AddMouseButtonEvent(0, false);
            }
            ImGui::NewFrame();
            gameBackground();
            P.model.blurTex = blurTexture();
            if (menuOpen) drawMenu(P.model, P.actions, &menuOpen);
            drawBar(P.model, P.actions, sc.bar, menuOpen, &openMenu);
            ImGui::EndFrame();
            ImGui::Render();
            renderFrame(dev, menuOpen);
            if (f == frames - 1) {
                const std::string file = std::string(sc.name) + (tag.empty() ? std::string() : "-" + tag);
                const std::wstring path = L"screens\\ui-" + std::wstring(file.begin(), file.end()) + L".png";
                if (savePng(dev, path.c_str())) {
                    std::printf("saved %ls\n", path.c_str());
                } else {
                    std::printf("FAILED %ls\n", path.c_str());
                    ++failed;
                }
            }
            dev->Present(nullptr, nullptr, nullptr, nullptr);
        }
        // let the bar slide away between scenes
        for (int f = 0; f < 60; ++f) {
            ImGui_ImplDX9_NewFrame();
            ImGui_ImplWin32_NewFrame();
            io.DeltaTime = 1.0f / 30.0f;
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            ImGui::NewFrame();
            drawBar(P.model, P.actions, false, false, &openMenu);
            ImGui::EndFrame();
        }
    }

    blurRelease();
    for (IDirect3DTexture9* t : g_iconTex) t->Release();
    ImGui_ImplDX9_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    dev->Release();
    d3d->Release();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return failed;
}

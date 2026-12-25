// Draws the tool sheet without the game (hidden window, D3D9) and saves a picture.
//   sheet_preview.exe <ui-core\fonts> <out.bmp> [w h] [empty|marked|used] [@x,y click ...] [text to type into the command line]
#include <windows.h>

#include <d3d9.h>

#include <stdio.h>
#include <string.h>

#include <algorithm>

#ifdef small
#undef small // rpcndr.h
#endif
#include "../sheet.h"
#include "backends/imgui_impl_dx9.h"
#include "backends/imgui_impl_win32.h"

namespace {
bool saveBmp(IDirect3DDevice9* dev, const char* path) {
    IDirect3DSurface9 *back = nullptr, *sys = nullptr;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back))) return false;
    D3DSURFACE_DESC d;
    back->GetDesc(&d);
    D3DLOCKED_RECT r;
    if (FAILED(dev->CreateOffscreenPlainSurface(d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &sys, nullptr)) || FAILED(dev->GetRenderTargetData(back, sys)) ||
        FAILED(sys->LockRect(&r, nullptr, D3DLOCK_READONLY)))
        return false;
    BITMAPFILEHEADER f = {};
    BITMAPINFOHEADER i = {};
    i.biSize = sizeof(i); i.biWidth = LONG(d.Width); i.biHeight = -LONG(d.Height); i.biPlanes = 1; i.biBitCount = 32;
    f.bfType = 0x4d42; f.bfOffBits = sizeof(f) + sizeof(i); f.bfSize = f.bfOffBits + d.Width * d.Height * 4;
    FILE* out = nullptr;
    if (fopen_s(&out, path, "wb")) return false;
    fwrite(&f, sizeof(f), 1, out);
    fwrite(&i, sizeof(i), 1, out);
    for (UINT y = 0; y < d.Height; y++) fwrite(static_cast<const char*>(r.pBits) + size_t(y) * size_t(r.Pitch), 4, d.Width, out);
    fclose(out);
    sys->UnlockRect(); sys->Release(); back->Release();
    return true;
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    const int w = argc > 4 ? atoi(argv[3]) : 1600, h = argc > 4 ? atoi(argv[4]) : 900;
    const char* scene = argc > 5 ? argv[5] : "marked";
    HWND wnd = CreateWindowW(L"STATIC", L"sheet", WS_POPUP, 0, 0, w, h, nullptr, nullptr, nullptr, nullptr);
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferWidth = UINT(w); pp.BackBufferHeight = UINT(h); pp.hDeviceWindow = wnd;
    IDirect3DDevice9* dev = nullptr;
    if (!d3d || FAILED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, wnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev))) { puts("no device"); return 1; }
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    const float scale = (std::max)(1.0f, float(h) / 1080.0f);
    const std::string fonts = argv[1];
    sheet::View v = {};
    v.text = io.Fonts->AddFontFromFileTTF((fonts + "\\Barlow-Regular.ttf").c_str(), 16 * scale);
    v.small = io.Fonts->AddFontFromFileTTF((fonts + "\\Barlow-Medium.ttf").c_str(), 13 * scale);
    if (!v.text || !v.small) { puts("fonts missing"); return 1; }
    ImGui_ImplWin32_Init(wnd);
    ImGui_ImplDX9_Init(dev);
    const std::vector<std::string> names = {"StadiumPlatformRoad", "StadiumRoadMain", "StadiumCircuitBase", "StadiumDirtHill"};
    const std::vector<editor::CommandInfo> actions = {{"set", "<block>", "fills the area"}, {"replace", "[old] <new>", "swaps blocks"}, {"clear", "", "empties the area"}, {"copy", "", "remembers the area"}, {"paste", "", "copy at the cursor"}, {"undo", "[n]", "back"}, {"redo", "[n]", "forward"}, {"cut", "", "copy and clear"}, {"sphere", "<block> <radius>", "at the cursor"}, {"size", "", "of the area"}};
    static const char* const keys[sheet::kKeyCount] = {"Ctrl+F7", "Ctrl+F8", "Ctrl+F10", "Ctrl+Del", "Ctrl+Z", "Ctrl+Y", "Ctrl+X", "Ctrl+C", "Ctrl+V", "Ctrl+B", "Ctrl+T", "Ctrl+E"};
    std::copy(keys, keys + sheet::kKeyCount, v.keys);
    v.ready = true; v.occupied = 1; v.names = &names; v.actions = &actions; v.scale = scale;
    v.block = "StadiumPlatformRoad"; v.blockFits = true; v.last = "14,9,11";
    if (strcmp(scene, "empty") == 0) v.block = "";
    else {
        v.set[0] = v.set[1] = true; v.pos[0] = "10,9,12"; v.pos[1] = "20,14,16";
        v.area = "11 x 6 x 5 cells, 14 blocks"; v.hasBlocks = true;
    }
    if (strcmp(scene, "one") == 0) v.set[1] = false;
    if (strcmp(scene, "used") == 0) v.copied = 14;
    if (strcmp(scene, "paste") == 0) { v.copied = 14; v.mouse = 3; v.fit = 12; v.replace = 3; v.out = 2; }
    int step = 0, arg = 6;
    for (int frame = 0; frame < 40 + 12 * (argc > 6 ? argc - 6 : 0); frame++) {
        ImGui_ImplDX9_NewFrame();
        ImGui_ImplWin32_NewFrame();
        io.DisplaySize = ImVec2(float(w), float(h));
        if (frame == 5 && strcmp(scene, "used") == 0) { sheet::note(true, "> //set hand"); sheet::note(true, "330 blocks placed"); sheet::note(false, "Unknown block: Stadiumroud"); }
        if (frame > 10 && arg < argc) { // one argument every 12 frames
            float x, y;
            const bool click = sscanf_s(argv[arg], "@%f,%f", &x, &y) == 2;
            if (click) {
                if (step == 0) io.AddMousePosEvent(x, y);
                if (step == 3) io.AddMouseButtonEvent(0, true);
                if (step == 5) io.AddMouseButtonEvent(0, false);
                if (step == 8) io.AddMousePosEvent(-1, -1);
            } else {
                if (step == 0) sheet::typeCommand();
                // a trailing # presses Tab, a trailing ! Enter
                std::string t = argv[arg];
                const char last = t.back();
                if (last == '#' || last == '!') t.pop_back();
                const ImGuiKey key = last == '#' ? ImGuiKey_Tab : ImGuiKey_Enter;
                if (step == 4) io.AddInputCharactersUTF8(t.c_str());
                if (step == 6 && last != t.back()) io.AddKeyEvent(key, true);
                if (step == 7 && last != t.back()) io.AddKeyEvent(key, false);
            }
            if (++step == 12) { step = 0; arg++; }
        }
        ImGui::NewFrame();
        std::vector<std::string> commands;
        sheet::draw(v, &commands);
        for (const std::string& c : commands) printf("command: %s\n", c.c_str());
        ImGui::Render();
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(58, 92, 44), 1.0f, 0);
        dev->BeginScene();
        ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
        dev->EndScene();
    }
    printf("typing %d\n", io.WantTextInput);
    puts(saveBmp(dev, argv[2]) ? "saved" : "not saved");
    return 0;
}

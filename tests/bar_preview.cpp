// Renders the search bar of the game's lists (browsersearch_draw.h, gamefont_atlas.h) offscreen over a screenshot of
// the list and saves a PNG, to check the look without the game.
//   bar_preview.exe <replays|tracks> <screenshot.png> <dx> <dy> <United_00.dds> <out.png> [text]
// The screenshot is a crop of a 2560x1369 window; dx, dy: window position of the crop's top left corner. The bar is
// placed with the numbers of my layout log (2026-12-17), so it lands where the host would put it.
#include <windows.h>

#include <d3d9.h>

#include <initguid.h>
#include <wincodec.h>

#include "backends/imgui_impl_dx9.h"
#include "backends/imgui_impl_win32.h"
#include "common/util.h"
#include "host/game/browsersearch_draw.h"
#include "horizon_ui/gamefont_atlas.h"
#include "imgui.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace horizon;
using namespace horizon::bsearch;

namespace {

LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

IWICImagingFactory* wic() {
    static IWICImagingFactory* f = nullptr;
    if (!f) CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    return f;
}

bool loadPng(const wchar_t* path, std::vector<BYTE>* bgra, UINT* w, UINT* h) {
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    bool ok = SUCCEEDED(wic()->CreateDecoderFromFilename(path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &dec)) &&
              SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(wic()->CreateFormatConverter(&conv)) &&
              SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
              SUCCEEDED(conv->GetSize(w, h));
    if (ok) {
        bgra->resize(static_cast<size_t>(*w) * *h * 4);
        ok = SUCCEEDED(conv->CopyPixels(nullptr, *w * 4, static_cast<UINT>(bgra->size()), bgra->data()));
    }
    if (conv) conv->Release();
    if (frame) frame->Release();
    if (dec) dec->Release();
    return ok;
}

IDirect3DTexture9* texture(IDirect3DDevice9* dev, const BYTE* bgra, UINT w, UINT h, bool rgba) {
    IDirect3DTexture9* tex = nullptr;
    if (FAILED(dev->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr))) return nullptr;
    D3DLOCKED_RECT lr;
    tex->LockRect(0, &lr, nullptr, 0);
    for (UINT y = 0; y < h; y++) {
        BYTE* d = static_cast<BYTE*>(lr.pBits) + static_cast<size_t>(y) * lr.Pitch;
        const BYTE* s = bgra + static_cast<size_t>(y) * w * 4;
        for (UINT x = 0; x < w; x++) {
            d[x * 4 + 0] = rgba ? s[x * 4 + 2] : s[x * 4 + 0];
            d[x * 4 + 1] = s[x * 4 + 1];
            d[x * 4 + 2] = rgba ? s[x * 4 + 0] : s[x * 4 + 2];
            d[x * 4 + 3] = s[x * 4 + 3];
        }
    }
    tex->UnlockRect(0);
    return tex;
}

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
                for (UINT x = 0; x < desc.Width; ++x)
                    for (int c = 0; c < 3; c++) rgb[(static_cast<size_t>(y) * desc.Width + x) * 3 + c] = src[x * 4 + c];
            }
            sys->UnlockRect();
            IWICStream* stream = nullptr;
            IWICBitmapEncoder* enc = nullptr;
            IWICBitmapFrameEncode* frame = nullptr;
            if (SUCCEEDED(wic()->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path, GENERIC_WRITE)) &&
                SUCCEEDED(wic()->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) && SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache)) &&
                SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
                SUCCEEDED(frame->SetSize(desc.Width, desc.Height))) {
                WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
                frame->SetPixelFormat(&fmt);
                ok = SUCCEEDED(frame->WritePixels(desc.Height, desc.Width * 3, static_cast<UINT>(rgb.size()), rgb.data())) &&
                     SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
            }
            if (frame) frame->Release();
            if (enc) enc->Release();
            if (stream) stream->Release();
        }
    }
    if (sys) sys->Release();
    back->Release();
    return ok;
}

// The two lists as my layout log has them (menu units).
BarInput inputFor(bool tracks) {
    BarInput in;
    if (!tracks) {
        const float nav[6] = {-0.3906f, -0.0312f, 0.25f, 0.3906f, 0.0312f, 0.0f}, head[6] = {-0.4531f, -0.0312f, -0.01f, 0.4531f, 0.0312f, 0.0f};
        in.navBar = controlRect(0.3594f, 0.6094f, nav);
        in.header = controlRect(0.3594f, 0.6875f, head);
        in.titleChars = 7; // "Replays"
        return in;
    }
    const float nav[6] = {-0.3281f, -0.0312f, 0.25f, 0.3281f, 0.0312f, 0.0f}, head[6] = {-0.2344f, -0.0156f, -0.01f, 0.2344f, 0.0156f, 0.0f};
    const float slot[6] = {0, 0, 0, 0.0312f, 0.0312f, 0};
    in.navBar = controlRect(0.3594f, 0.6094f, nav);
    in.header = controlRect(0.3594f, 0.6875f, head);
    in.titleChars = 22; // "Verfügbare Challenges:"
    in.startFrac = 0.62f;
    in.slot = true;
    in.slotRect = controlRect(-0.1406f, 0.5781f, slot);
    return in;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 7) {
        std::printf("bar_preview <replays|tracks> <screenshot.png> <dx> <dy> <United_00.dds> <out.png> [text]\n");
        return 1;
    }
    const bool tracks = std::wcscmp(argv[1], L"tracks") == 0;
    const float dx = static_cast<float>(_wtof(argv[3])), dy = static_cast<float>(_wtof(argv[4]));
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::vector<BYTE> bg;
    UINT bw = 0, bh = 0;
    if (!loadPng(argv[2], &bg, &bw, &bh)) {
        std::printf("cannot read %ls\n", argv[2]);
        return 2;
    }
    WNDCLASSEXW wc = {sizeof(wc), CS_CLASSDC, wndProc, 0, 0, GetModuleHandleW(nullptr), nullptr, nullptr, nullptr, nullptr, L"barpreview", nullptr};
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"bar preview", WS_POPUP, 0, 0, static_cast<int>(bw), static_cast<int>(bh), nullptr, nullptr,
                              wc.hInstance, nullptr);
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferWidth = bw;
    pp.BackBufferHeight = bh;
    pp.hDeviceWindow = hwnd;
    IDirect3DDevice9* dev = nullptr;
    if (!d3d || FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev))) {
        std::printf("no device\n");
        return 3;
    }
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX9_Init(dev);
    IDirect3DTexture9* bgTex = texture(dev, bg.data(), bw, bh, false);

    std::string file;
    ImFont* gf = nullptr;
    const char* why = "";
    ImFontAtlas* atlas = readFile(argv[5], file) ? gamefont::buildAtlas(file, &gf, &why) : nullptr;
    if (atlas) {
        unsigned char* px = nullptr;
        int w = 0, h = 0;
        atlas->GetTexDataAsRGBA32(&px, &w, &h);
        atlas->SetTexID(reinterpret_cast<ImTextureID>(texture(dev, px, static_cast<UINT>(w), static_cast<UINT>(h), true)));
    } else {
        std::printf("game font: %s\n", file.empty() ? "no file" : why);
    }
    char text[256] = {};
    if (argc >= 8) std::snprintf(text, sizeof(text), "%s", utf8(argv[7]).c_str());

    const BarLayout L0 = barLayout(inputFor(tracks), 2560, 1369);
    BarLayout L = L0; // in the crop
    auto shift = [&](PixRect& r) {
        r.l -= dx;
        r.r -= dx;
        r.t -= dy;
        r.b -= dy;
    };
    shift(L.title);
    shift(L.field);
    for (float& x : L.btnX) x -= dx;
    L.btnY -= dy;
    std::printf("layout ok %d, field %.0f-%.0f (crop), buttons %d\n", L0.ok, L.field.l, L.field.r, L.buttons);
    for (int frame = 0; frame < 3; frame++) {
        ImGui_ImplDX9_NewFrame();
        ImGui_ImplWin32_NewFrame();
        io.DisplaySize = ImVec2(static_cast<float>(bw), static_cast<float>(bh));
        ImGui::NewFrame();
        ImGui::GetBackgroundDrawList()->AddImage(reinterpret_cast<ImTextureID>(bgTex), ImVec2(0, 0), ImVec2(static_cast<float>(bw), static_cast<float>(bh)));
        const float right = L.buttons == 2 ? L.btnX[1] + L.btnRx * 1.15f : L.field.r + 2.0f;
        if (bsdraw::beginTight("##field", L.field.l - 2.0f, L.title.t, right, L.title.b)) {
            bsdraw::drawField(L.field, text, sizeof(text), false, gf, nullptr);
            if (L.buttons == 2) {
                bsdraw::roundButton("##a", ImVec2(L.btnX[0], L.btnY), L.btnRx, L.btnR, true, 0, "By name", gf, nullptr);
                bsdraw::roundButton("##n", ImVec2(L.btnX[1], L.btnY), L.btnRx, L.btnR, false, 1, "Newest first", gf, nullptr);
            }
            ImGui::End();
        }
        if (L.buttons == 1) {
            const float pad = L.btnR * 0.2f;
            if (bsdraw::beginTight("##slot", L.btnX[0] - L.btnRx - pad, L.btnY - L.btnR - pad, L.btnX[0] + L.btnRx + pad, L.btnY + L.btnR + pad)) {
                bsdraw::roundButton("##o", ImVec2(L.btnX[0], L.btnY), L.btnRx, L.btnR, false, 0, "By name", gf, nullptr);
                ImGui::End();
            }
        }
        ImGui::Render();
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0);
        dev->BeginScene();
        ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
        dev->EndScene();
    }
    const bool ok = savePng(dev, argv[6]);
    std::printf("%s %ls\n", ok ? "saved" : "FAILED", argv[6]);
    return ok ? 0 : 5;
}

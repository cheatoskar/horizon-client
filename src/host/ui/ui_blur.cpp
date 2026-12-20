// The blurred game behind the menu ("glass"). Once a frame while the menu is open: the back buffer goes to half and
// quarter size (StretchRect, bilinear), then a separable Gaussian (blur.hlsl, precompiled in blur_ps.h) runs twice per
// direction at quarter size. The menu draws the result over the whole display under a dark tint.
// Every object here is in D3DPOOL_DEFAULT (render targets) or belongs to the device: blurRelease() must run before
// each Reset, else the game's Reset fails and a fullscreen toggle hangs the game.
#include "host/ui/ui_blur.h"

#include <windows.h>
#include <d3d9.h>

#include "blur_ps.h"

namespace horizon {
namespace ui {

namespace {

struct BlurState {
    IDirect3DDevice9* dev = nullptr;     // the device the objects belong to (not owned)
    IDirect3DPixelShader9* ps = nullptr;
    IDirect3DSurface9* full = nullptr;   // a plain copy of a multisampled back buffer (StretchRect cannot scale those)
    IDirect3DTexture9* half = nullptr;
    IDirect3DTexture9* a = nullptr;      // quarter size: the copy, then the result
    IDirect3DTexture9* b = nullptr;      // quarter size, between passes
    UINT bbW = 0, bbH = 0, w = 0, h = 0;
    D3DFORMAT bbFormat = D3DFMT_UNKNOWN;
    D3DMULTISAMPLE_TYPE bbMs = D3DMULTISAMPLE_NONE;
    bool failed = false;                 // something did not work: no more tries until blurRelease
    bool ready = false;                  // a holds a picture
};
BlurState g;

template <class T>
void drop(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

void dropAll() {
    drop(g.ps);
    drop(g.full);
    drop(g.half);
    drop(g.a);
    drop(g.b);
    g.dev = nullptr;
    g.bbW = g.bbH = g.w = g.h = 0;
    g.bbFormat = D3DFMT_UNKNOWN;
    g.bbMs = D3DMULTISAMPLE_NONE;
    g.ready = false;
}

// A render-target texture in the back buffer's format, else plain 8-bit RGBA.
bool makeTarget(IDirect3DDevice9* dev, UINT w, UINT h, D3DFORMAT f, IDirect3DTexture9** out) {
    if (SUCCEEDED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, f, D3DPOOL_DEFAULT, out, nullptr)) && *out) return true;
    *out = nullptr;
    return f != D3DFMT_A8R8G8B8 && SUCCEEDED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, out, nullptr)) &&
           *out;
}

bool make(IDirect3DDevice9* dev, const D3DSURFACE_DESC& bd) {
    dropAll();
    g.dev = dev;
    g.bbW = bd.Width;
    g.bbH = bd.Height;
    g.bbFormat = bd.Format;
    g.bbMs = bd.MultiSampleType;
    g.w = bd.Width / 4 > 0 ? bd.Width / 4 : 1;
    g.h = bd.Height / 4 > 0 ? bd.Height / 4 : 1;
    const UINT hw = bd.Width / 2 > 0 ? bd.Width / 2 : 1, hh = bd.Height / 2 > 0 ? bd.Height / 2 : 1;
    if (FAILED(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(kBlurPs), &g.ps)) || !g.ps) return false;
    if (bd.MultiSampleType != D3DMULTISAMPLE_NONE &&
        (FAILED(dev->CreateRenderTarget(bd.Width, bd.Height, bd.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &g.full, nullptr)) || !g.full))
        return false;
    return makeTarget(dev, hw, hh, bd.Format, &g.half) && makeTarget(dev, g.w, g.h, bd.Format, &g.a) && makeTarget(dev, g.w, g.h, bd.Format, &g.b);
}

struct Vtx {
    float x, y, z, rhw, u, v;
};

// One Gaussian pass from src into dst along (dx, dy) texels.
void pass(IDirect3DDevice9* dev, IDirect3DTexture9* src, IDirect3DTexture9* dst, float dx, float dy) {
    IDirect3DSurface9* s = nullptr;
    if (FAILED(dst->GetSurfaceLevel(0, &s)) || !s) return;
    dev->SetRenderTarget(0, s);
    s->Release();
    const D3DVIEWPORT9 vp = {0, 0, g.w, g.h, 0.0f, 1.0f};
    dev->SetViewport(&vp);
    dev->SetTexture(0, src);
    const float c[4] = {dx / static_cast<float>(g.w), dy / static_cast<float>(g.h), 0.0f, 0.0f};
    dev->SetPixelShaderConstantF(0, c, 1);
    const float W = static_cast<float>(g.w), H = static_cast<float>(g.h);
    const Vtx q[4] = {{-0.5f, -0.5f, 0.0f, 1.0f, 0.0f, 0.0f},
                      {W - 0.5f, -0.5f, 0.0f, 1.0f, 1.0f, 0.0f},
                      {-0.5f, H - 0.5f, 0.0f, 1.0f, 0.0f, 1.0f},
                      {W - 0.5f, H - 0.5f, 0.0f, 1.0f, 1.0f, 1.0f}};
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(Vtx));
}

void passStates(IDirect3DDevice9* dev) {
    dev->SetVertexShader(nullptr);
    dev->SetPixelShader(g.ps);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
}

} // namespace

bool blurUpdate(void* device) {
    auto* dev = static_cast<IDirect3DDevice9*>(device);
    if (!dev || g.failed) return false;
    IDirect3DSurface9* back = nullptr;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) || !back) return false;
    D3DSURFACE_DESC bd = {};
    back->GetDesc(&bd);
    if (dev != g.dev || bd.Width != g.bbW || bd.Height != g.bbH || bd.Format != g.bbFormat || bd.MultiSampleType != g.bbMs || !g.a) {
        if (!make(dev, bd)) {
            dropAll();
            g.failed = true;
            back->Release();
            return false;
        }
    }
    D3DCAPS9 caps = {};
    const D3DTEXTUREFILTERTYPE filter =
        SUCCEEDED(dev->GetDeviceCaps(&caps)) && (caps.StretchRectFilterCaps & D3DPTFILTERCAPS_MINFLINEAR) ? D3DTEXF_LINEAR : D3DTEXF_NONE;

    // what the game had: states (state block), render target and depth surface (not in a state block)
    IDirect3DStateBlock9* saved = nullptr;
    if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &saved))) saved = nullptr;
    IDirect3DSurface9* oldRt = nullptr;
    IDirect3DSurface9* oldDs = nullptr;
    dev->GetRenderTarget(0, &oldRt);
    dev->GetDepthStencilSurface(&oldDs);

    bool ok = true;
    IDirect3DSurface9* from = back;
    if (g.full) {
        ok = SUCCEEDED(dev->StretchRect(back, nullptr, g.full, nullptr, D3DTEXF_NONE));
        from = g.full;
    }
    IDirect3DSurface9* halfS = nullptr;
    IDirect3DSurface9* aS = nullptr;
    ok = ok && SUCCEEDED(g.half->GetSurfaceLevel(0, &halfS)) && SUCCEEDED(g.a->GetSurfaceLevel(0, &aS));
    ok = ok && SUCCEEDED(dev->StretchRect(from, nullptr, halfS, nullptr, filter));
    ok = ok && SUCCEEDED(dev->StretchRect(halfS, nullptr, aS, nullptr, filter));
    if (halfS) halfS->Release();
    if (aS) aS->Release();
    if (ok && SUCCEEDED(dev->BeginScene())) {
        dev->SetDepthStencilSurface(nullptr);
        passStates(dev);
        pass(dev, g.a, g.b, 1.0f, 0.0f);
        pass(dev, g.b, g.a, 0.0f, 1.0f);
        pass(dev, g.a, g.b, 2.0f, 0.0f); // the second round reads twice as far: a wider blur at the same cost
        pass(dev, g.b, g.a, 0.0f, 2.0f);
        dev->SetTexture(0, nullptr);
        dev->EndScene();
    } else {
        ok = false;
    }

    dev->SetRenderTarget(0, oldRt ? oldRt : back);
    dev->SetDepthStencilSurface(oldDs);
    if (saved) {
        saved->Apply();
        saved->Release();
    }
    if (oldRt) oldRt->Release();
    if (oldDs) oldDs->Release();
    back->Release();
    if (!ok) {
        dropAll();
        g.failed = true;
        return false;
    }
    g.ready = true;
    return true;
}

void blurRelease() {
    dropAll();
    g.failed = false;
}

unsigned long long blurTexture(float* w, float* h) {
    if (w) *w = static_cast<float>(g.w);
    if (h) *h = static_cast<float>(g.h);
    return g.ready && g.a ? static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(g.a)) : 0ull;
}

} // namespace ui
} // namespace horizon

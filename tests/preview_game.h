// The fake game picture of the previews (ui_preview, plugin_preview), drawn with Direct3D 9 before the menu so the
// menu's blur (ui_blur.cpp) reads it from the back buffer as it reads the game's frame in the host.
#pragma once

#include <windows.h>
#include <d3d9.h>

namespace preview {

struct GameVtx {
    float x, y, z, rhw;
    DWORD c;
};

inline void quad(IDirect3DDevice9* dev, float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, DWORD c0, DWORD c1, DWORD c2,
                 DWORD c3) {
    const GameVtx v[4] = {{x0, y0, 0, 1, c0}, {x1, y1, 0, 1, c1}, {x3, y3, 0, 1, c3}, {x2, y2, 0, 1, c2}};
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(GameVtx));
}

// A dusk sky, a bright horizon, a track with its yellow line and a row of lights. Call outside BeginScene.
inline void drawFakeGame(IDirect3DDevice9* dev, float w, float h) {
    if (FAILED(dev->BeginScene())) return;
    dev->SetPixelShader(nullptr);
    dev->SetVertexShader(nullptr);
    dev->SetTexture(0, nullptr);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    dev->SetRenderState(D3DRS_ZENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    const float hy = h * 0.45f;
    // sky: deep blue to a warm horizon
    quad(dev, 0, 0, w, 0, w, hy, 0, hy, D3DCOLOR_XRGB(40, 70, 120), D3DCOLOR_XRGB(90, 60, 110), D3DCOLOR_XRGB(240, 150, 90), D3DCOLOR_XRGB(170, 190, 210));
    // ground
    quad(dev, 0, hy, w, hy, w, h, 0, h, D3DCOLOR_XRGB(70, 95, 70), D3DCOLOR_XRGB(80, 90, 60), D3DCOLOR_XRGB(30, 40, 32), D3DCOLOR_XRGB(28, 36, 30));
    // the track and its line
    const DWORD road = D3DCOLOR_XRGB(52, 56, 66);
    quad(dev, w * 0.42f, hy, w * 0.58f, hy, w * 0.9f, h, w * 0.1f, h, road, road, road, road);
    const DWORD line = D3DCOLOR_XRGB(255, 200, 80);
    quad(dev, w * 0.495f, hy, w * 0.505f, hy, w * 0.53f, h, w * 0.47f, h, line, line, line, line);
    // lights along the horizon
    const DWORD lamp = D3DCOLOR_XRGB(255, 225, 160);
    for (int i = 0; i < 18; ++i) {
        const float cx = w * (0.05f + 0.055f * static_cast<float>(i)), cy = h * 0.38f + static_cast<float>(i % 3) * 14.0f, r = 6.0f;
        quad(dev, cx, cy - r, cx + r, cy, cx, cy + r, cx - r, cy, lamp, lamp, lamp, lamp);
    }
    // a red and a blue car-ish block on the track
    const DWORD red = D3DCOLOR_XRGB(220, 40, 40), blue = D3DCOLOR_XRGB(40, 110, 230);
    quad(dev, w * 0.44f, h * 0.72f, w * 0.49f, h * 0.72f, w * 0.49f, h * 0.8f, w * 0.44f, h * 0.8f, red, red, red, red);
    quad(dev, w * 0.535f, h * 0.6f, w * 0.565f, h * 0.6f, w * 0.565f, h * 0.65f, w * 0.535f, h * 0.65f, blue, blue, blue, blue);
    dev->EndScene();
}

} // namespace preview

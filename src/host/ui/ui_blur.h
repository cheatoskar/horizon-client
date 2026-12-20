// The blurred game behind the menu (ui_blur.cpp, Direct3D 9). Horizon's part of the menu glass; horizon-ui-core only
// gets the texture (Model::blurTex, HorizonStyle.menu_blur).
#pragma once

namespace horizon {
namespace ui {

// blurUpdate copies the back buffer (device: the IDirect3DDevice9*) into a quarter-size texture and blurs it; call it
// once a frame while the menu is open, before the menu is rendered and outside BeginScene/EndScene. False when it
// cannot (then the menu shows the plain tint; after a failure it stays off until blurRelease). blurRelease drops every
// Direct3D object of it: before a Reset, on a new device, at the end. blurTexture: the ImTextureID (0 until the first
// blurUpdate) and its size.
bool blurUpdate(void* device);
void blurRelease();
unsigned long long blurTexture(float* w = nullptr, float* h = nullptr);

} // namespace ui
} // namespace horizon

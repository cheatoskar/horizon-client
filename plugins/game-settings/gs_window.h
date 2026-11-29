// Borderless window: the game windowed, without caption and border, covering the monitor it is on. Pure helpers
// (no game memory), so the window code in gs_plugin.cpp stays small and the rules are unit-tested (gs_tests.cpp).
#pragma once

#include <windows.h>

namespace gs {

enum WindowMode { kWindowed = 0, kFullscreen = 1, kBorderless = 2 };

constexpr LONG kFrameStyles = WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_BORDER | WS_DLGFRAME;
constexpr LONG kFrameExStyles = WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_WINDOWEDGE | WS_EX_STATICEDGE;

// The window style without its frame: a popup.
inline LONG borderlessStyle(LONG style) { return (style & ~kFrameStyles) | WS_POPUP; }
inline LONG borderlessExStyle(LONG ex) { return ex & ~kFrameExStyles; }

// The style to go back to from borderless: the one saved before (saved != 0), else a normal game window.
inline LONG windowedStyle(LONG current, LONG saved) {
    if (saved & WS_CAPTION) return saved;
    return (current & ~WS_POPUP) | WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
}

// Which mode the window is in now: fullscreen from the game's flag; borderless = windowed, no caption, client area
// as large as the monitor.
inline int windowModeOf(bool fullscreen, LONG style, int clientW, int clientH, int monitorW, int monitorH) {
    if (fullscreen) return kFullscreen;
    if (!(style & WS_CAPTION) && clientW == monitorW && clientH == monitorH && monitorW > 0) return kBorderless;
    return kWindowed;
}

} // namespace gs

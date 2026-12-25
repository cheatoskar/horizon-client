// Dear ImGui on the game's device: the menu, the Horizon bar, the plugins' overlays, the window
// messages and the per-frame work (game poll, events, queued calls, hotkeys). Runs in our Present
// detour on the game's thread, after the device plugins' pre_present and before the call on.
#include "host/host.h"

#include <d3d9.h>
#include <intrin.h>
#include <psapi.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

#include "common/hotkeys.h"
#include "common/util.h"
#include "host/bridge.h"
#include "host/input_gate.h"
#include "host/stats.h"
#include "host/panels.h"
#include "host/toasts.h"
#include "host/plugins.h"
#include "horizon_ui/ui.h"
#include "horizon_ui/host_keys.h"
#include "horizon_ui/scale.h"
#include "host/ui/ui_blur.h"
#include "horizon_ui/ui_common.h" // the themed button
#include "imgui.h"
#include "imgui_internal.h" // ErrorRecoveryStoreState / TryToRecoverState after a plugin threw
#include "backends/imgui_impl_dx9.h"
#include "backends/imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace horizon {
namespace {

ImGuiContext* g_ctx = nullptr;
// HorizonHost_DrawVideoWidgets (ABI 1.13): a context of its own for the widgets drawn into a video's frame or a photo,
// sharing the screen's font atlas and drawn with the screen's DirectX 9 backend. The screen's context is never touched
// by it, so its windows, input and frame stay as they are (a second frame in it made every window "appear" again).
ImGuiContext* g_videoCtx = nullptr;
bool g_videoPass = false;         // the widgets are being drawn into a video frame (imguiContext() is g_videoCtx)
HorizonVideoFrame g_videoFrame = {};
int32_t g_videoLastMs = -1;       // the video clock at the last video frame (ImGui's frame time)
bool g_uiOff = false;      // the host's own frame threw three times: no Horizon UI, no input taken
bool g_testFault = false;  // tests\host_test.cpp: the next frame throws in host code
bool g_backends = false;   // ImGui's DX9/Win32 backends set up on the game's device
bool g_lost = false;       // between Reset before/after
// Dear ImGui ran a frame at the last Present. When nothing of Horizon is on screen no ImGui frame runs: its
// WantCaptureMouse and the bar's hover state are then those of the last frame drawn. Closed with the pointer over
// the menu, that said "Horizon wants the mouse" for good, and every click of the game was swallowed (2026-12-06:
// input-display and tmvs switched off, the menu closed, then no click reached the game). The window procedure
// trusts them only while this is set; the input queued while no frame ran is dropped when frames start again.
bool g_uiLive = false;
HWND g_hwnd = nullptr;
WNDPROC g_origProc = nullptr;
bool g_menu = false;
bool g_barShown = false;
bool g_barEnabled = true;
int g_menuHotkey = 0;
HorizonStyle g_style = {};
std::vector<LogEntry> g_logCopy;
std::vector<ui::LogLine> g_logLines;
unsigned g_logSeen = 0;
bool g_shutdownDone = false;
bool g_swallowed[3] = {};
bool g_panelsShown = false; // a detached panel window was drawn in the last frame
bool g_pluginWinShown = false; // a free plugin window (bar, left click) was drawn in the last frame
bool g_searchBarShown = false; // the search bar over the game's replay list was drawn in the last frame (browsersearch.cpp)
bool g_pluginInput = false; // a plugin's own window takes clicks and typing (HORIZON_HOST_FLAG_INPUT)
bool g_pluginClicks = false; // the left mouse button is a plugin's everywhere (HORIZON_HOST_FLAG_CLICKS)
// layout mode ("Edit layout")
bool g_layout = false;
int g_layoutHotkey = 0;
// Display: base scale from the screen height, the player's content scale and menu size (host.json ui.*)
float g_baseScale = 1.0f;
long g_screenH = 1080;
int g_contentPct = 100;      // effective
bool g_reloadFonts = false;  // a new content scale waits for the next frame
bool g_reloadIcons = false;  // a new module icon style waits for the next frame
volatile LONG g_wheelSteps = 0; // Ctrl + mouse wheel in the menu, collected by the window procedure
HorizonUiMetrics g_metrics = {};
bool g_welcome = false;      // the first-start screen comes with the next menu open (until its Start)
bool g_blurFailed = false;   // logged once: the blur did not work on this device (plain tint)

// The scale rule is horizon-ui-core's (horizon_ui/scale.h), so OpenTMF's host computes the same sizes.
int menuSizeAuto() { return ui::menuSizeAutoPct(static_cast<float>(g_screenH)); }
int contentAuto() { return ui::contentAutoPct(static_cast<float>(g_screenH)); }
int menuSizeSetting() { return ui::menuSizeSettingFrom(hostSettingInt(ui::keys::kMenuSize, 0)); }
int contentSetting() { return ui::contentSettingFrom(hostSettingInt(ui::keys::kContentScale, 0)); }
int menuSizePct() { return menuSizeSetting() ? menuSizeSetting() : menuSizeAuto(); }
// General -> Display: the menu fullscreen or as a window (host.json ui.menu_mode, 0 = the theme's own), the blur
int menuModeSetting() {
    const int v = hostSettingInt("ui.menu_mode", ui::kMenuByTheme);
    return v == ui::kMenuFullscreen || v == ui::kMenuWindow ? v : ui::kMenuByTheme;
}
bool blurSetting() { return hostSettingInt("ui.blur", 1) != 0; }
// General -> Display -> Background (host.json "ui.background"): 0 Light, 1 Medium (default), 2 Dark.
int backgroundSetting() { return ui::backgroundFromSetting(hostSettingInt("ui.background", ui::kBackgroundMedium)); }
int contentPctWanted() { return contentSetting() ? contentSetting() : contentAuto(); }

// The UI scale in use: the player's (screen height x text size), made smaller when the menu would not fit
// the game window (TMUF at 640x480 on a 1440p screen). Plugins get the same through style() and ui_metrics().
long g_fitW = 0, g_fitH = 0; // the window size the current scale was fitted to
float effectiveScale(int contentPct) {
    const float user = g_baseScale * static_cast<float>(contentPct) / 100.0f;
    RECT rc = {};
    // no size (minimised, Alt+Tab): keep what is in use
    if (!g_hwnd || !GetClientRect(g_hwnd, &rc) || rc.right <= 0 || rc.bottom <= 0) return g_fitW ? ui::scale() : user;
    g_fitW = rc.right - rc.left;
    g_fitH = rc.bottom - rc.top;
    const bool full = ui::menuFullscreen(menuModeSetting(), hostSettingInt("ui.theme", ui::kThemeStadium));
    return ui::displayScale(static_cast<float>(g_screenH), static_cast<float>(g_fitW), static_cast<float>(g_fitH), contentPct, menuSizeSetting(), full)
        .scale;
}

// The game is in a race (or the editor's test drive): no input taken on TMNF/TMUF then.
bool racing() {
    const int s = game().gameState();
    return s == HORIZON_STATE_SOLO_RACE || s == HORIZON_STATE_NET_RACE || s == HORIZON_STATE_END_RACE || s == HORIZON_STATE_EDITOR ||
           game().raceRunning();
}

// HorizonHost_SetCaptureActive (TMVS photos/clips): while set the host draws and takes nothing.
// Heartbeat: without a new call it ends by itself after kCaptureTimeoutMs.
constexpr ULONGLONG kCaptureTimeoutMs = 10000;
volatile LONG g_captureOn = 0;
volatile ULONGLONG g_captureLast = 0;

// Photo mode (ABI minor 10): HORIZON_HOST_FLAG_PHOTO from a plugin (TMVS modules) or HorizonHost_SetPhotoMode from a mod
// next to the host (TMVS standalone), with the same 10 s heartbeat. Every widget, panel, the bar, toasts and the windows
// plugins draw in DrawOverlay leave the screen while the menu is closed; the menu still opens.
volatile LONG g_photoOn = 0;
volatile ULONGLONG g_photoLast = 0;

bool photoHide() {
    if (hostFlagsAll() & HORIZON_HOST_FLAG_PHOTO) return true;
    if (!g_photoOn) return false;
    if (GetTickCount64() - g_photoLast > kCaptureTimeoutMs) {
        if (InterlockedExchange(&g_photoOn, 0)) HWARN("photo mode: no call for 10 s, the widgets are back");
        return false;
    }
    return true;
}

// The windows plugins began in DrawOverlay this frame (it runs first after NewFrame, so every window active by now is
// theirs) are not rendered; their content ran, so their state goes on (a randomizer run keeps its clock and events).
void hideWindowsSoFar() {
    ImGuiContext& g = *ImGui::GetCurrentContext();
    for (ImGuiWindow* w : g.Windows)
        if (w && w->LastFrameActive == g.FrameCount) w->Hidden = true;
}

bool captureActive() {
    if (!g_captureOn) return false;
    if (GetTickCount64() - g_captureLast > kCaptureTimeoutMs) {
        if (InterlockedExchange(&g_captureOn, 0)) HWARN("capture: no call for 10 s, Horizon UI is back");
        return false;
    }
    return true;
}

void* hostAlloc(size_t size, void*) { return malloc(size); }
void hostFree(void* p, void*) { free(p); }

// The theme for plugins (ABI 1.8): tokens, scaled radii and fonts. Rebuilt with the fonts (scale, theme).
void fillStyle() { ui::fillHorizonStyle(g_style); }

// horizon-ui-core's bundled fonts (ui-core/fonts) are RCDATA resources of host.dll (host.rc).
bool bundledFont(const char* file, const void** data, int* size) {
    static const struct {
        const char* file;
        int id;
    } kFonts[] = {{"lucide-subset.ttf", 120},           {"BarlowCondensed-ExtraBoldItalic.ttf", 121}, {"BarlowCondensed-Bold.ttf", 122},
                  {"Barlow-Regular.ttf", 123},          {"Barlow-Medium.ttf", 124},                   {"Barlow-SemiBold.ttf", 125},
                  {"NotoFallback-Subset.ttf", 126}};
    for (const auto& f : kFonts) {
        if (strcmp(f.file, file) != 0) continue;
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&bundledFont), &self);
        HRSRC r = self ? FindResourceW(self, MAKEINTRESOURCEW(f.id), MAKEINTRESOURCEW(10)) : nullptr; // RT_RCDATA
        HGLOBAL g = r ? LoadResource(self, r) : nullptr;
        const void* p = g ? LockResource(g) : nullptr;
        if (!p || SizeofResource(self, r) == 0) return false;
        *data = p;
        *size = static_cast<int>(SizeofResource(self, r));
        return true;
    }
    return false;
}

// General -> Display -> Theme (host.json "ui.theme"): 0 Stadium (default), 1 Exchange, 2 Classic.
int themeSetting() { return ui::themeFromSetting(hostSettingInt("ui.theme", ui::kThemeStadium)); }
// The theme the player wants for this game; true when it differs from the one in use (fonts and style follow). The
// Background level goes with it (the tint's alpha in the theme's tokens).
bool pickTheme() {
    ui::setBackground(backgroundSetting());
    return ui::setTheme(themeSetting(), state().game.game);
}

bool isKeyMsg(UINT m) { return KeyMsgGate::isKeyMsg(m); }

// Horizon has the keyboard: the menu or layout mode is on, or a text field of a free plugin window (menu closed)
// or of a plugin's own window (HORIZON_HOST_FLAG_INPUT) is focused. Then no key press reaches the game, neither as a
// window message nor through DirectInput (Enter and Backspace typed into a field would restart or respawn the car).
// The ImGui context must be current.
bool keyboardCaptured() {
    return g_menu || g_layout || ((g_pluginWinShown || g_searchBarShown || g_pluginInput) && ImGui::GetIO().WantTextInput);
}

KeyMsgGate g_keyGate; // the game's view of the window key messages (input_gate.h)

bool isMouseMsg(UINT m) { return m >= WM_MOUSEFIRST && m <= WM_MOUSELAST; }
// The pointer is Horizon's (the bar, the top edge, the menu): the game's window procedure gets no WM_MOUSEMOVE. On
// every game where the host holds the game's input (not with Competition Patch): the reason is TMNF/TMUF, where
// TmForever.exe takes its pointer position and its "the mouse moved in the last 5 s, show the pointer" time from
// WM_MOUSEMOVE (window procedure 0x528cd0 -> 0x8fb490, read by 0x8fad50), so it moved its own pointer and put the
// Windows one back under Horizon's. On ESWC, Sunrise and Original they are withheld too: in those frames the game is
// meant to get no mouse input at all (its DirectInput mouse is held as well), and the next move after the pointer is
// the game's again reaches it as before. Set by overlayFrame (setCursorHeld).
volatile LONG g_mouseMovesHeld = 0;
int buttonOf(UINT m, bool& up) {
    up = m == WM_LBUTTONUP || m == WM_RBUTTONUP || m == WM_MBUTTONUP;
    if (m == WM_LBUTTONDOWN || m == WM_LBUTTONUP || m == WM_LBUTTONDBLCLK) return 0;
    if (m == WM_RBUTTONDOWN || m == WM_RBUTTONUP || m == WM_RBUTTONDBLCLK) return 1;
    if (m == WM_MBUTTONDOWN || m == WM_MBUTTONUP || m == WM_MBUTTONDBLCLK) return 2;
    return -1;
}

LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_DESTROY && !g_shutdownDone) {
        g_shutdownDone = true;
        HLOG("window: the game window closes: plugins shut down");
        bridgeStop();
        pluginsShutdownAll();
        statsStop();
        hostConfigSave(true);
    }
    if (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP) hotkeysKeyMessage(msg, w, l);
    // '/' in the game's replay list (TMNF/TMUF): the search dialog, opened in the next frame; not while Horizon types
    if (msg == WM_KEYDOWN && !keyboardCaptured()) browserSearchKeyMessage(msg, static_cast<uintptr_t>(w), static_cast<intptr_t>(l));
    bool keysCaptured = false;
    if (g_backends && g_ctx && !g_uiOff && !captureActive()) {
        ImGui::SetCurrentContext(g_ctx);
        bool take = false;
        if (g_menu && msg == WM_MOUSEWHEEL && (GET_KEYSTATE_WPARAM(w) & MK_CONTROL)) {
            // Ctrl + wheel in the menu: text size, not a scroll
            InterlockedExchangeAdd(&g_wheelSteps, GET_WHEEL_DELTA_WPARAM(w) > 0 ? 1 : -1);
            return 0;
        }
        // Competition Patch loaded (also later): the game gets every key message as without Horizon
        const bool handsOff = isKeyMsg(msg) && inputHandsOff();
        const bool typing = keyboardCaptured();
        keysCaptured = typing && !handsOff;
        if (typing && msg == WM_KEYDOWN && ImGui::GetIO().WantTextInput) {
            if (handsOff) {
                // no WM_CHAR made for the game: the field gets its characters directly
                BYTE keys[256];
                wchar_t chars[8];
                const int n = GetKeyboardState(keys) ? ToUnicode(static_cast<UINT>(w), static_cast<UINT>((l >> 16) & 0xff), keys, chars, 8, 0) : 0;
                for (int i = 0; i < n; i++) ImGui::GetIO().AddInputCharacterUTF16(chars[i]);
            } else {
                // the game never turns keys into characters: make the WM_CHAR for a focused text field
                MSG queued;
                if (!PeekMessageW(&queued, h, WM_CHAR, WM_CHAR, PM_NOREMOVE)) {
                    MSG key{h, msg, w, l, 0, {}};
                    TranslateMessage(&key);
                }
            }
        }
        ImGui_ImplWin32_WndProcHandler(h, msg, w, l);
        if (g_menu || g_layout) {
            if (isMouseMsg(msg)) take = true;
        } else if (isMouseMsg(msg) && msg != WM_MOUSEMOVE && g_uiLive && (ui::barHovered() || ImGui::GetIO().WantCaptureMouse)) {
            take = true; // over Horizon's bar or a window drawn at the last frame (no frame: nothing of Horizon to click)
        } else if (msg == WM_MOUSEMOVE && InterlockedCompareExchange(&g_mouseMovesHeld, 0, 0)) {
            take = true; // Horizon's pointer moved (ImGui has it above), the game's stays where it was
        } else if (g_pluginClicks && g_uiLive && (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) && !inputHandsOff()) {
            take = true; // its release below
        }
        bool up = false;
        const int b = buttonOf(msg, up);
        if (b >= 0) {
            if (up) {
                take = g_swallowed[b];
                g_swallowed[b] = false;
            } else {
                g_swallowed[b] = take;
            }
        }
        if (take) return 0;
    }
    // key messages: presses and characters stay away from the game while Horizon has the keyboard, the release of
    // a key the game saw go down always reaches it (tracked also while Horizon takes nothing, so nothing sticks)
    if (isKeyMsg(msg) && !g_keyGate.pass(msg, w, keysCaptured)) return 0;
    return CallWindowProcW(g_origProc, h, msg, w, l);
}

void openLauncher() {
    HWND w = FindWindowW(nullptr, L"TM Horizon");
    if (w) {
        ShowWindow(w, SW_RESTORE);
        SetForegroundWindow(w);
        HLOG("menu: TM Horizon brought to the front");
    } else {
        HLOG("menu: TM Horizon is not running");
    }
}

void openLogFolder() {
    const std::wstring folder = folderOf(logFilePath());
    if (!folder.empty()) ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void menuHotkey(void*) {
    if (g_layout) setLayoutMode(false, "the menu key");
    setMenuOpen(!g_menu, "its key");
}
void layoutHotkey(void*) { setLayoutMode(!g_layout, "its key"); }

// The content scale the player wants, fitted to the window, now applied: fonts rebuilt in place, style and
// metrics updated. Cheap when nothing changed (called every frame). Between frames only (no ImGui frame open).
void applyContentScale(bool force) {
    const int want = contentPctWanted();
    const float s = effectiveScale(want);
    const bool themeChanged = pickTheme();
    if (!force && !themeChanged && want == g_contentPct && std::fabs(s - ui::scale()) < 0.001f) return;
    if (themeChanged) HLOG("menu: theme %s", ui::themeName(ui::theme()));
    g_contentPct = want;
    ui::reloadFonts(s);
    ui::applyStyle(s);
    fillStyle();
    ImGui_ImplDX9_InvalidateDeviceObjects(); // the font texture is made again by the next NewFrame
    const float user = g_baseScale * static_cast<float>(want) / 100.0f;
    HLOG("menu: text and icons %d%% (UI scale %.2f%s, window %ldx%ld)", want, s, s < user - 0.001f ? ", made smaller to fit" : "",
         g_fitW, g_fitH);
}

ui::Model buildModel() {
    ui::Model m;
    const HostState& s = state();
    m.hostVersion = kHostVersion;
    m.gameName = s.game.name;
    m.exeVersion = s.game.version;
    m.profileName = s.profileName;
    m.menuKey = hotkeyText(g_menuHotkey);
    m.logPath = utf8(logFilePath());
    m.safeMode = s.safeMode;
    m.online = isOnlineNow();
    m.runGate = runGate();
    m.gameState = gameStateText(game().gameState());
    for (auto& up : plugins()) {
        const Plugin* p = up.get();
        ui::PluginView v;
        v.id = p->id;
        v.name = p->name;
        v.version = p->version;
        v.author = p->author;
        v.description = p->description;
        v.status = p->status;
        v.statusText = p->statusText;
        if (p->running && p->enabled && pluginGated(p)) {
            v.status = ui::PluginStatus::Blocked;
            v.statusText = game().onlineKnown() ? "solo only: paused online" : "solo only: paused";
        }
        if (p->restartNote && v.status == ui::PluginStatus::On) v.statusText = "restart for some changes";
        v.enabled = pluginSwitchPosition(p);
        v.hasMenu = p->running && p->drawMenu != nullptr;
        v.liveToggle = p->live;
        v.restartToSwitch = pluginSwitchNeedsRestart(p);
        if (v.restartToSwitch)
            v.restartText = p->running ? "Applies after a restart." : "Needs a restart: this module hooks the game at start.";
        v.soloOnly = p->soloOnly;
        v.panels = panelViews(p->id);
        {
            float x = -1, y = -1, w = 0, h = 0;
            if (sscanf_s(hostSetting("pwin." + p->id, "").c_str(), "%f,%f,%f,%f", &x, &y, &w, &h) == 4) {
                v.winX = x;
                v.winY = y;
                v.winW = w;
                v.winH = h;
            }
        }
        v.minW = p->manifest.uiMinW;
        v.minH = p->manifest.uiMinH;
        v.prefW = p->manifest.uiPrefW;
        v.prefH = p->manifest.uiPrefH;
        for (auto& pv : v.panels) pv.label = panelTabLabel(pv);
        m.plugins.push_back(v);
    }
    for (const auto& r : hotkeyRows()) {
        ui::HotkeyView h;
        h.handle = r.handle;
        h.ownerId = r.owner;
        h.ownerName = r.ownerName;
        h.name = r.name;
        h.key = r.key;
        h.conflict = r.conflict;
        m.hotkeys.push_back(h);
    }
    if (g_menu) {
        const unsigned seen = logSnapshot(g_logSeen, g_logCopy);
        if (seen != g_logSeen) {
            g_logSeen = seen;
            g_logLines.clear();
            for (const auto& e : g_logCopy) g_logLines.push_back(ui::LogLine{e.level, e.text});
        }
        m.log = &g_logLines;
    }
    for (const auto& o : s.otherMods) m.otherMods.push_back(ui::OtherModView{o.name, o.version, o.file, o.kind, o.keys, o.note});
    m.barEnabled = g_barEnabled;
    m.menuHotkey = g_menuHotkey;
    m.menuKeySuggestions = {"Insert", "F2", "#", "+", "Ctrl+Tab"};
    m.onlineFix = (s.game.game & HORIZON_GAME_LEGACY) ? (hostSettingInt("OnlineFix", 1) ? 1 : 0) : -1;
    m.trackIndex = (s.game.game & HORIZON_GAME_FOREVER) ? trackIndexSetting() : -1;
    m.trackIndexBlocked = s.competitionPatch;
    m.browserSearch = (s.game.game & HORIZON_GAME_FOREVER) ? browserSearchSetting() : -1;
    m.replaysNewest = browserSearchOrder(true);
    m.tracksNewest = browserSearchOrder(false);
    // module groups (modules.json): only the features that apply to this game; a group without any is left out
    for (const ModuleGroup& grp : modulesConfig().groups) {
        ui::GroupView gv;
        gv.id = grp.id;
        gv.name = grp.name;
        gv.description = grp.description;
        for (const GroupMember& mem : grp.members) {
            ui::GroupFeatureView fv;
            fv.label = mem.label;
            if (mem.host) {
                if (mem.id != "login-fix" || m.onlineFix < 0) continue;
                fv.hostFeature = mem.id;
                fv.enabled = m.onlineFix == 1;
                fv.statusText = "Next start";
            } else {
                const ui::PluginView* pv = nullptr;
                for (const ui::PluginView& v : m.plugins)
                    if (v.id == mem.id) pv = &v;
                if (!pv || pv->status == ui::PluginStatus::WrongGame) continue;
                fv.pluginId = mem.id;
                fv.enabled = pv->enabled;
                fv.usable = pv->status != ui::PluginStatus::Failed && !s.safeMode;
                if (pv->status == ui::PluginStatus::Failed || pv->status == ui::PluginStatus::Blocked) fv.statusText = pv->statusText;
                else if (pv->status == ui::PluginStatus::NeedsRestart) fv.statusText = "Restart to apply";
            }
            gv.enabled = gv.enabled || fv.enabled;
            gv.features.push_back(fv);
        }
        if (!gv.features.empty()) m.groups.push_back(gv);
    }
    m.dnd = toastsDnd();
    m.holdToasts = toastsHold();
    m.bridgeEnabled = bridgeState() != HORIZON_BRIDGE_OFF || hostSettingInt("bridge.enabled", 1) != 0;
    m.bridgeText = bridgeStateText();
    m.bridgePaired = bridgePaired();
    m.bridgeState = bridgeState();
    m.menuSizeSetting = menuSizeSetting();
    m.menuSizeAuto = menuSizeAuto();
    m.menuSizePct = menuSizePct();
    m.contentSetting = contentSetting();
    m.contentAuto = contentAuto();
    m.contentPct = g_contentPct;
    m.layoutKey = hotkeyText(g_layoutHotkey);
    m.forever = (s.game.game & HORIZON_GAME_FOREVER) != 0;
    m.layoutAllowed = layoutAllowed(&m.layoutWhy);
    m.widgetOpacity = std::max(20, std::min(100, hostSettingInt("widgets.opacity", 65)));
    m.menuOpacity = std::max(50, std::min(100, hostSettingInt("menu.opacity", 94)));
    m.iconStyle = hostSettingInt("ui.icon_alt", 0) == 1 ? 1 : 0;
    m.theme = ui::theme();
    m.menuModeSetting = menuModeSetting();
    m.menuFullscreen = ui::menuFullscreen(m.menuModeSetting, m.theme);
    m.blur = blurSetting();
    m.background = backgroundSetting();
    m.blurTex = g_menu && m.blur ? ui::blurTexture() : 0;
    m.welcome = g_menu && g_welcome;
    if (g_menu) {
        for (const ToastHistoryEntry& h : toastsHistory()) m.recentToasts.push_back(ui::Model::Recent{h.owner, h.title, h.text, h.kind, h.missed});
        // the shared setup (the folder listing only while the menu is open)
        const SetupStatus st = setupStatus();
        m.setupAvailable = st.available;
        m.setupShared = st.wanted;
        m.setupRestart = st.restartNeeded;
        m.setupFiles = st.exports;
    }
    m.notes = s.notes;
    m.notes.push_back(std::string("Game: ") + game().status());
    if (s.tmvsLoaded) m.notes.push_back("TM Vibrant Shaders keeps its own Direct3D hook and menu.");
    return m;
}

ui::Actions makeActions() {
    ui::Actions a;
    a.setPluginEnabled = [](const std::string& id, bool on) { pluginSetEnabled(id, on); };
    a.drawPluginPage = [](const std::string& id) {
        const Plugin* p = findPlugin(id);
        if (p && p->running && p->drawMenu) pluginDrawMenu(id);
        else if (p && p->running) ImGui::TextDisabled("This mod has no settings.");
        else {
            // Off this start: say why and, where it can run, offer the switch right here (the module loads at
            // once, or after a restart for modules that hook the game at start), instead of a dead page.
            ImGui::TextDisabled("This mod is off (%s).", p && !p->statusText.empty() ? p->statusText.c_str() : "off");
            const bool canStart = p && !state().safeMode && p->status != ui::PluginStatus::WrongGame && p->status != ui::PluginStatus::Failed &&
                                  !p->loadQueued && p->wanted != 1;
            if (canStart) {
                ImGui::Spacing();
                if (ui::detail::button("Switch on")) pluginSetEnabled(id, true);
            }
        }
    };
    a.beginKeyCapture = [](int handle) { keyCaptureBegin(handle); };
    a.pollKeyCapture = [](int handle, std::string& out) { return keyCapturePoll(handle, out); };
    a.rebindHotkey = [](int handle, const std::string& key) { return hotkeyRebind(handle, key); };
    a.openLogFolder = &openLogFolder;
    a.openLauncher = &openLauncher;
    a.closeMenu = []() { setMenuOpen(false, "the menu"); };
    a.setGroupEnabled = [](const std::string& groupId, bool on) {
        const ModuleGroup* grp = modulesConfig().group(groupId);
        if (!grp) return;
        const uint32_t gameBit = state().game.game;
        for (const GroupMember& mem : grp->members) {
            if (mem.host) {
                if (mem.id == "login-fix" && (gameBit & HORIZON_GAME_LEGACY)) hostSetSettingInt("OnlineFix", on ? 1 : 0);
                continue;
            }
            const Plugin* p = findPlugin(mem.id);
            if (p && p->status != ui::PluginStatus::WrongGame && p->status != ui::PluginStatus::Failed) pluginSetEnabled(mem.id, on);
        }
        HLOG("menu: %s %s", grp->name.c_str(), on ? "on" : "off");
    };
    a.setOnlineFix = [](bool on) {
        hostSetSettingInt("OnlineFix", on ? 1 : 0);
        HLOG("menu: online login fix %s from the next start", on ? "on" : "off");
    };
    a.setTrackIndex = [](bool on) {
        hostSetSettingInt("TrackIndex", on ? 1 : 0);
        HLOG("menu: fast track lists %s from the next start", on ? "on" : "off");
    };
    a.setBrowserSearch = [](bool on) { browserSearchSetOn(on); };
    a.setListOrder = [](bool replays, bool newest) { browserSearchSetOrder(replays, newest); };
    a.drawPanelTab = [](const std::string& pluginId, const std::string& key) { panelDrawTab(pluginId, key); };
    a.setDnd = [](bool on) { toastsSetDnd(on); };
    a.setHoldToasts = [](bool on) { toastsSetHold(on); };
    a.setBridgeEnabled = [](bool on) { bridgeSetEnabled(on); };
    a.forgetBridge = []() { bridgeForget(); };
    a.saveWindow = [](const std::string& id, float x, float y, float w, float h) {
        char buf[96];
        snprintf(buf, sizeof(buf), "%.0f,%.0f,%.0f,%.0f", x, y, w, h);
        hostSetSetting("pwin." + id, buf);
    };
    a.setMenuSize = [](int pct) {
        hostSetSettingInt("ui.menu_size", pct);
        HLOG("menu: size %s", pct ? (std::to_string(pct) + "% of the screen").c_str() : "auto");
    };
    a.setContentScale = [](int pct) {
        hostSetSettingInt("ui.content_scale", pct ? std::max(80, std::min(125, pct)) : 0);
        g_reloadFonts = true;
    };
    a.toggleLayout = []() { setLayoutMode(!g_layout, "the menu"); };
    a.setTheme = [](int theme) {
        hostSetSettingInt("ui.theme", ui::themeFromSetting(theme));
        g_reloadFonts = true; // fonts, style and HorizonStyle again before the next frame
    };
    a.setMenuMode = [](int mode) {
        hostSetSettingInt("ui.menu_mode", mode == ui::kMenuWindow ? ui::kMenuWindow : ui::kMenuFullscreen);
        g_reloadFonts = true; // the fit of the UI scale follows the menu's room
        HLOG("menu: %s", mode == ui::kMenuWindow ? "window" : "fullscreen");
    };
    a.setBlur = [](bool on) {
        hostSetSettingInt("ui.blur", on ? 1 : 0);
        HLOG("menu: blur %s", on ? "on" : "off");
    };
    a.setBackground = [](int level) {
        level = ui::backgroundFromSetting(level);
        hostSetSettingInt("ui.background", level);
        ui::setBackground(level); // the tint (and HorizonStyle.menu_tint) at once
        HLOG("menu: background %s", level == ui::kBackgroundLight ? "light" : level == ui::kBackgroundDark ? "dark" : "medium");
    };
    a.finishWelcome = []() {
        // what the player picked counts as picked: the theme and the menu stay so, also if the defaults change
        hostSetSettingInt("ui.welcomeDone", 1);
        hostSetSettingInt("ui.welcomeVersion", ui::kWelcomeVersion);
        hostSetSettingInt("ui.theme", ui::theme());
        const bool full = ui::menuFullscreen(menuModeSetting(), ui::theme());
        hostSetSettingInt("ui.menu_mode", full ? ui::kMenuFullscreen : ui::kMenuWindow);
        hostConfigSave(true);
        g_welcome = false;
        HLOG("menu: first start done (%s, %s)", ui::themeName(ui::theme()), full ? "fullscreen" : "window");
    };
    a.showWelcome = []() {
        g_welcome = true; // with the menu open: the first-start screen instead of the menu, until its Start
        HLOG("menu: first-start screen opened again (General)");
    };
    a.setIconStyle = [](int style) {
        hostSetSettingInt("ui.icon_alt", style == 1 ? 1 : 0);
        g_reloadIcons = true;
    };
    a.setWidgetOpacity = [](int pct) { hostSetSettingInt("widgets.opacity", std::max(20, std::min(100, pct))); };
    a.setMenuOpacity = [](int pct) { hostSetSettingInt("menu.opacity", std::max(50, std::min(100, pct))); };
    a.setWidgetShown = [](const std::string& pluginId, const std::string& key, bool show) { panelSetWidgetShown(pluginId, key, show); };
    a.setBarEnabled = [](bool on) {
        g_barEnabled = on;
        hostSetSettingInt("bar", on ? 1 : 0);
        HLOG("menu: top-edge bar %s", on ? "on" : "off");
    };
    // shared setup: a toast says what happened
    auto toast = [](unsigned kind, const char* title, const std::string& text) {
        HorizonToast t = {};
        t.size = sizeof(t);
        t.kind = kind;
        t.title = title;
        t.text = text.c_str();
        toastsPush("Horizon", t);
    };
    a.setSharedSetup = [toast](bool on) {
        if (setupSetShared(on)) toast(HORIZON_TOAST_INFO, on ? "Shared setup on" : "Shared setup off", "Restart to apply.");
    };
    a.copySetupFromGame = [toast]() {
        if (setupCopyFromGame()) toast(HORIZON_TOAST_OK, "Setup copied", setupStatus().active ? "Restart to apply." : "");
    };
    a.resetSharedSetup = [toast]() {
        if (setupReset()) toast(HORIZON_TOAST_OK, "Shared setup reset", setupStatus().active ? "Restart to apply." : "");
    };
    a.exportSetup = [toast]() {
        std::string file, err;
        if (setupExport(file, err)) toast(HORIZON_TOAST_OK, "Setup exported", file);
        else toast(HORIZON_TOAST_ERROR, "Export failed", err);
    };
    a.importSetup = [toast](const std::string& file) {
        std::string err;
        if (setupImport(file, err)) toast(HORIZON_TOAST_OK, "Setup imported", "Restart to apply.");
        else toast(HORIZON_TOAST_ERROR, "Import failed", err);
    };
    a.openSetupFolder = []() {
        const SetupStatus st = setupStatus();
        if (st.folder.empty()) return;
        const std::wstring folder = st.folder + L"setups\\";
        ensureDir(folder);
        ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    };
    return a;
}

bool down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

bool foreground() {
    HWND f = GetForegroundWindow();
    return f && (f == g_hwnd || GetAncestor(f, GA_ROOTOWNER) == GetAncestor(g_hwnd, GA_ROOTOWNER));
}

// The pointer touches the top edge of the game window's client area.
bool mouseAtTop() {
    POINT p;
    if (!GetCursorPos(&p) || !ScreenToClient(g_hwnd, &p)) return false;
    RECT rc;
    GetClientRect(g_hwnd, &rc);
    return p.y <= 2 && p.y >= -2 && p.x >= 0 && p.x < rc.right;
}

// Horizon's pointer (MouseDrawCursor) follows the Windows pointer. TmForever.exe hides the Windows pointer in a race
// and puts it back to the middle of the game window (0x8fad50 -> SetCursorPos at 0x8faeb7): with Horizon's pointer
// shown, every move was undone, so Horizon's pointer circled around the middle of the picture ("my normal pointer
// moves wildly in the middle", 2026-12-06). While Horizon shows its pointer, nobody but Horizon moves the Windows
// pointer: the gate sits in user32's own import of win32u!NtUserSetCursorPos, so it catches the exe's import, a
// GetProcAddress lookup, d3d9.dll's SetCursorPosition and other mods alike (b68abd1 patched only the exe's import
// and no call was ever held). Only when user32's code is what the detour expects (user32CursorSlot below); else, and
// on older Windows without that import, the exe's own import, as before. The first call from
// each module is logged (and the first held one), so the next log names whoever moves the pointer. Not with
// Competition Patch (it owns the input).
using SetCursorPosFn = BOOL(WINAPI*)(int, int);
SetCursorPosFn g_origSetCursorPos = nullptr;
volatile LONG g_cursorHeld = 0; // Horizon shows its pointer: SetCursorPos from other modules waits
HMODULE g_selfModule = nullptr; // Horizon's own calls (Dear ImGui's WantSetMousePos) always pass
void* volatile g_cursorCallers[8] = {};     // modules whose first SetCursorPos call was logged
void* volatile g_cursorHeldCallers[8] = {}; // modules whose first held call was logged

HMODULE moduleOf(const void* address) {
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(address), &m))
        return nullptr;
    return m;
}

// true the first time this module is put into the table (8 modules at most, then nothing more is logged)
bool firstFrom(void* volatile* table, HMODULE m) {
    void* key = m ? static_cast<void*>(m) : reinterpret_cast<void*>(1); // code outside a module
    for (int i = 0; i < 8; i++) {
        void* had = InterlockedCompareExchangePointer(&table[i], key, nullptr);
        if (!had) return true;
        if (had == key) return false;
    }
    return false;
}

BOOL WINAPI setCursorPosDetour(int x, int y) {
    void* from = _ReturnAddress(); // user32!SetCursorPos only jumps through the slot: this is the caller
    const HMODULE m = moduleOf(from);
    const bool ours = m && m == g_selfModule;
    const bool held = !ours && InterlockedCompareExchange(&g_cursorHeld, 0, 0) != 0;
    if (!ours && firstFrom(held ? g_cursorHeldCallers : g_cursorCallers, m)) {
        char where[160];
        describeAddress(from, where, sizeof(where));
        if (held)
            HLOG("input: SetCursorPos(%d, %d) from %s while Horizon shows its pointer: held back (first held call from there)", x, y, where);
        else
            HLOG("input: SetCursorPos(%d, %d) from %s (first call from there)", x, y, where);
    }
    if (held) return TRUE;
    return g_origSetCursorPos ? g_origSetCursorPos(x, y) : FALSE;
}

bool readCode(void* dst, const void* src, size_t n) {
    __try {
        memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The slot in user32 that user32!SetCursorPos jumps through, when the detour may go there (input_gate.h:
// cursorJumpSlot, cursorStubTwoArgs); nullptr and the reason otherwise.
void** user32CursorSlot(const char** why) {
    HMODULE user32 = GetModuleHandleW(L"user32.dll"), win32u = GetModuleHandleW(L"win32u.dll");
    const void* entry = user32 ? reinterpret_cast<const void*>(GetProcAddress(user32, "SetCursorPos")) : nullptr;
    const void* nt = win32u ? reinterpret_cast<const void*>(GetProcAddress(win32u, "NtUserSetCursorPos")) : nullptr;
    if (!entry || !nt) {
        *why = "no win32u!NtUserSetCursorPos";
        return nullptr;
    }
    uint8_t code[6] = {};
    const uintptr_t slot = readCode(code, entry, sizeof(code)) ? cursorJumpSlot(code, sizeof(code)) : 0;
    MODULEINFO mi = {};
    const uintptr_t lo = reinterpret_cast<uintptr_t>(user32);
    if (!slot || !GetModuleInformation(GetCurrentProcess(), user32, &mi, sizeof(mi)) || slot < lo || slot + sizeof(void*) > lo + mi.SizeOfImage) {
        *why = "user32!SetCursorPos is not a jump through its own import";
        return nullptr;
    }
    void* inSlot = nullptr;
    if (!readCode(&inSlot, reinterpret_cast<const void*>(slot), sizeof(inSlot)) || inSlot != nt) {
        *why = "user32's slot does not hold win32u!NtUserSetCursorPos (another mod?)";
        return nullptr;
    }
    uint8_t stub[32] = {};
    if (!readCode(stub, nt, sizeof(stub)) || !cursorStubTwoArgs(stub, sizeof(stub))) {
        *why = "win32u!NtUserSetCursorPos is not the known two-argument stub";
        return nullptr;
    }
    return reinterpret_cast<void**>(slot);
}

void cursorGateInstall() {
    static bool s_done = false;
    if (s_done || inputHandsOff()) return;
    s_done = true;
    g_selfModule = moduleOf(reinterpret_cast<const void*>(&setCursorPosDetour));
    // user32's slot only after its code is checked: the detour has SetCursorPos's arguments, a different stub on
    // another Windows build would get them wrong and crash
    const char* why = "";
    void** slot = user32CursorSlot(&why);
    if (slot) {
        g_origSetCursorPos = reinterpret_cast<SetCursorPosFn>(*slot); // before the slot points to the detour
        if (writePointer(slot, reinterpret_cast<void*>(&setCursorPosDetour))) {
            HLOG("input: SetCursorPos waits while Horizon shows its pointer (every module but Horizon, in user32)");
            return;
        }
        why = "user32's slot cannot be written";
    }
    HLOG("input: pointer gate not in user32 (%s): the exe's own import instead", why);
    void* orig = nullptr;
    if (patchImport(GetModuleHandleW(nullptr), "user32.dll", "SetCursorPos", reinterpret_cast<void*>(&setCursorPosDetour), &orig) && orig) {
        g_origSetCursorPos = reinterpret_cast<SetCursorPosFn>(orig);
        HLOG("input: SetCursorPos waits while Horizon shows its pointer (only the exe's import)");
    } else {
        g_origSetCursorPos = nullptr;
        HWARN("input: SetCursorPos not gated (the exe has no SetCursorPos import either)");
    }
}

// The first ImGui frame after frames without one: nothing held from before (a button or key whose release came while
// no frame ran, or was never seen), nothing queued in between, the pointer where it is now. Before ImGui's NewFrame.
void resumeInput() {
    ImGuiIO& io = ImGui::GetIO();
    io.ClearEventsQueue();
    io.ClearInputMouse();
    io.ClearInputKeys();
    POINT p = {};
    if (g_hwnd && GetCursorPos(&p) && ScreenToClient(g_hwnd, &p)) io.AddMousePosEvent(static_cast<float>(p.x), static_cast<float>(p.y));
}

// cursor: Horizon shows its pointer (other modules' SetCursorPos waits). moves: the game's window procedure gets no
// WM_MOUSEMOVE (every game whose input the host holds; needed on TMNF/TMUF, see g_mouseMovesHeld). Both edges are
// logged with the pointer.
void setCursorHeld(bool cursor, bool moves = false) {
    const bool on = cursor && !inputHandsOff();
    const LONG was = InterlockedExchange(&g_cursorHeld, on ? 1 : 0);
    InterlockedExchange(&g_mouseMovesHeld, on && moves ? 1 : 0);
    if ((was != 0) != on && g_hwnd) {
        POINT p = {};
        GetCursorPos(&p);
        ScreenToClient(g_hwnd, &p);
        if (on)
            HLOG("input: Horizon's pointer in use at %ld,%ld of the window (others' SetCursorPos waits%s)", p.x, p.y,
                 moves ? ", the game gets no pointer moves" : "");
        else
            HLOG("input: pointer back to the game at %ld,%ld of the window", p.x, p.y);
    }
}

// States Dear ImGui's DX9 backend does not set, so the game's values stayed in force for the menu. TM Original left
// texture coordinate generation / a texture transform set while it loaded a map (the intro camera), and the menu read
// its font texture at wrong coordinates: see-through panels and stretched glyph strokes. Set here; the caller keeps
// the game's values in a state block and puts them back after the menu is drawn.
void cleanStates(IDirect3DDevice9* dev) {
    dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_MIPMAPLODBIAS, 0);
    dev->SetSamplerState(0, D3DSAMP_MAXMIPLEVEL, 0);
    dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    for (DWORD st = 1; st < 8; st++) {
        dev->SetTextureStageState(st, D3DTSS_COLOROP, D3DTOP_DISABLE);
        dev->SetTextureStageState(st, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
        dev->SetTexture(st, nullptr);
    }
    dev->SetRenderState(D3DRS_WRAP0, 0);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    dev->SetRenderState(D3DRS_TEXTUREFACTOR, 0xFFFFFFFF);
}

void render(IDirect3DDevice9* dev) {
    ImDrawData* dd = ImGui::GetDrawData();
    if (!dd || dd->CmdListsCount == 0) return;
    IDirect3DSurface9* back = nullptr;
    IDirect3DSurface9* oldRt = nullptr;
    bool switched = false;
    if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && SUCCEEDED(dev->GetRenderTarget(0, &oldRt))) {
        if (oldRt != back) switched = SUCCEEDED(dev->SetRenderTarget(0, back));
    }
    // the glass: this frame's game picture, blurred, before the menu is drawn over it (its draw data already uses the texture)
    if (g_menu && blurSetting() && !ui::blurUpdate(dev) && !g_blurFailed) {
        g_blurFailed = true;
        HWARN("menu: no blur on this device, plain tint behind the menu");
    }
    IDirect3DStateBlock9* game = nullptr; // the game's states, back after the menu (its own state cache trusts them)
    if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &game))) game = nullptr;
    if (SUCCEEDED(dev->BeginScene())) {
        cleanStates(dev);
        ImGui_ImplDX9_RenderDrawData(dd);
        dev->EndScene();
    }
    if (game) {
        game->Apply();
        game->Release();
    }
    if (switched) dev->SetRenderTarget(0, oldRt);
    if (oldRt) oldRt->Release();
    if (back) back->Release();
}

// The video frame's draw data, laid out on a screen screenW x screenH (the game's height), onto the picture's rect: every
// vertex and clip rect scaled by s and moved by (x, y), the clip rects kept on the target; the display becomes the whole target.
void placeVideoDrawData(ImDrawData* dd, float s, float x, float y, float targetW, float targetH) {
    for (int n = 0; n < dd->CmdListsCount; n++) {
        ImDrawList* list = dd->CmdLists[n];
        for (int i = 0; i < list->VtxBuffer.Size; i++) {
            ImDrawVert& v = list->VtxBuffer[i];
            v.pos.x = v.pos.x * s + x;
            v.pos.y = v.pos.y * s + y;
        }
        for (int i = 0; i < list->CmdBuffer.Size; i++) {
            ImVec4& c = list->CmdBuffer[i].ClipRect;
            c = ImVec4(c.x * s + x, c.y * s + y, c.z * s + x, c.w * s + y);
            // a part of a larger picture (a photo's tile): scissor rects stay on the target (empty ones are skipped)
            c.x = std::max(0.0f, std::min(targetW, c.x));
            c.y = std::max(0.0f, std::min(targetH, c.y));
            c.z = std::max(0.0f, std::min(targetW, c.z));
            c.w = std::max(0.0f, std::min(targetH, c.w));
        }
    }
    dd->DisplayPos = ImVec2(0.0f, 0.0f);
    dd->DisplaySize = ImVec2(targetW, targetH);
}

// Draws the video frame's draw data into target with the screen's DX9 backend (the screen's context current). Inside the
// game's scene (TMVS calls at its camera end or the frame end) BeginScene fails and the drawing goes into that scene.
void renderVideo(IDirect3DDevice9* dev, IDirect3DSurface9* target, ImDrawData* dd) {
    IDirect3DSurface9* saved[4] = {};
    IDirect3DSurface9* savedDepth = nullptr;
    for (DWORD i = 0; i < 4; i++) dev->GetRenderTarget(i, &saved[i]);
    dev->GetDepthStencilSurface(&savedDepth);
    IDirect3DStateBlock9* game = nullptr;
    if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &game))) game = nullptr;
    dev->SetRenderTarget(0, target);
    for (DWORD i = 1; i < 4; i++) dev->SetRenderTarget(i, nullptr);
    dev->SetDepthStencilSurface(nullptr); // the game's may be smaller than the video's frame
    const bool began = SUCCEEDED(dev->BeginScene());
    cleanStates(dev);
    for (DWORD st = 0; st < 8; st++) {
        dev->SetTextureStageState(st, D3DTSS_TEXCOORDINDEX, st);
        dev->SetTextureStageState(st, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    }
    // inside the game's frame: instancing may be left on (the state block gives it back)
    dev->SetStreamSourceFreq(0, 1);
    dev->SetStreamSourceFreq(1, 1);
    ImGui_ImplDX9_RenderDrawData(dd);
    if (began) dev->EndScene();
    if (game) {
        game->Apply();
        game->Release();
    }
    if (saved[0]) dev->SetRenderTarget(0, saved[0]);
    for (DWORD i = 1; i < 4; i++) dev->SetRenderTarget(i, saved[i]);
    for (IDirect3DSurface9* t : saved)
        if (t) t->Release();
    dev->SetDepthStencilSurface(savedDepth);
    if (savedDepth) savedDepth->Release();
}

// HorizonHost_DrawVideoWidgets. -1: nothing possible now (no overlay, lost device, UI off, wrong thread, bad arguments).
// part (HorizonHost_DrawVideoWidgetsPart): the rect is a larger picture of which the target shows a part (a tile of a
// hi-res photo): it may reach past the target's edges, only what falls on the target is drawn.
int drawVideoWidgets(IDirect3DDevice9* dev, IDirect3DSurface9* target, int x, int y, int w, int h, int kind, int timeMs, bool part) {
    if (!dev || !target || w < 16 || h < 16 || (kind != static_cast<int>(HORIZON_VIDEO_EXPORT) && kind != static_cast<int>(HORIZON_VIDEO_PHOTO)))
        return -1;
    if (!g_ctx || !g_backends || g_lost || g_uiOff || g_videoPass) return -1;
    if (state().mainThread && GetCurrentThreadId() != state().mainThread) return -1;
    D3DSURFACE_DESC desc = {};
    if (FAILED(target->GetDesc(&desc)) || !(desc.Usage & D3DUSAGE_RENDERTARGET)) return -1;
    if (!part && (x < 0 || y < 0 || static_cast<UINT>(x + w) > desc.Width || static_cast<UINT>(y + h) > desc.Height)) return -1;
    // a part: at most 64k pixels a side, and it must cover some of the target
    if (part && (w > 65536 || h > 65536 || x > 65536 || y > 65536 || x < -65536 || y < -65536 || x + w <= 0 || y + h <= 0 ||
                 x >= static_cast<int>(desc.Width) || y >= static_cast<int>(desc.Height)))
        return -1;
    ImGuiContext* const before = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(g_ctx);
    ImGuiIO& screen = ImGui::GetIO();
    // the font texture comes with the screen's first frame (and again after a Reset)
    if (!screen.Fonts || !screen.Fonts->IsBuilt() || !screen.Fonts->TexID || !screen.BackendRendererUserData || screen.DisplaySize.y < 1.0f) {
        ImGui::SetCurrentContext(before);
        return -1;
    }
    if (!g_videoCtx) {
        g_videoCtx = ImGui::CreateContext(screen.Fonts);
        ImGui::SetCurrentContext(g_videoCtx);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange;
        io.ConfigErrorRecoveryEnableAssert = false;
        io.ConfigErrorRecoveryEnableTooltip = false;
        ImGui::SetCurrentContext(g_ctx);
        HLOG("video: widgets drawn into %s (%dx%d, the screen %.0fx%.0f)", kind == static_cast<int>(HORIZON_VIDEO_PHOTO) ? "a photo" : "a video's frames", w, h,
             screen.DisplaySize.x, screen.DisplaySize.y);
    }
    const ImGuiStyle style = ImGui::GetStyle();
    ImFont* const font = screen.FontDefault;
    const float fontScale = screen.FontGlobalScale;
    // a screen as tall as the game's, as wide as the picture's aspect: the widgets keep their size to the picture's height
    const float s = static_cast<float>(h) / screen.DisplaySize.y;
    const float vw = static_cast<float>(w) / s, vh = screen.DisplaySize.y;
    g_videoFrame.size = sizeof(g_videoFrame);
    g_videoFrame.kind = static_cast<uint32_t>(kind);
    g_videoFrame.serial++;
    g_videoFrame.time_ms = kind == static_cast<int>(HORIZON_VIDEO_EXPORT) ? timeMs : -1;
    g_videoFrame.width = static_cast<float>(w);
    g_videoFrame.height = static_cast<float>(h);
    g_videoFrame.scale = s;
    ImGui::SetCurrentContext(g_videoCtx);
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(vw, vh);
    io.FontDefault = font;
    io.FontGlobalScale = fontScale;
    float dt = 1.0f / 60.0f;
    if (g_videoFrame.time_ms >= 0 && g_videoLastMs >= 0 && g_videoFrame.time_ms > g_videoLastMs)
        dt = std::min(1.0f, static_cast<float>(g_videoFrame.time_ms - g_videoLastMs) / 1000.0f);
    g_videoLastMs = g_videoFrame.time_ms;
    io.DeltaTime = dt;
    ImGui::GetStyle() = style;
    int drawn = 0;
    g_videoPass = true;
    try {
        ImGui::NewFrame();
        drawn = panelsDrawVideo(static_cast<uint32_t>(kind), vw, vh);
        ImGui::EndFrame();
        ImGui::Render();
    } catch (...) {
        HERR("video: error while drawing the widgets of a video frame");
        ImGuiContext& g = *ImGui::GetCurrentContext();
        if (g.WithinFrameScope) {
            ImGui::ErrorRecoveryTryToRecoverState(&g.StackSizesInNewFrame);
            ImGui::EndFrame();
        }
        drawn = -1;
    }
    g_videoPass = false;
    ImDrawData* dd = drawn > 0 ? ImGui::GetDrawData() : nullptr;
    if (dd && dd->CmdListsCount > 0)
        placeVideoDrawData(dd, s, static_cast<float>(x), static_cast<float>(y), static_cast<float>(desc.Width), static_cast<float>(desc.Height));
    ImGui::SetCurrentContext(g_ctx); // the screen's backend draws it
    if (dd && dd->CmdListsCount > 0) renderVideo(dev, target, dd);
    ImGui::SetCurrentContext(before);
    return drawn;
}

} // namespace

void* imguiContext() { return g_videoPass && g_videoCtx ? g_videoCtx : g_ctx; }
const HorizonVideoFrame* hostVideoFrame() { return g_videoPass ? &g_videoFrame : nullptr; }
void imguiAllocators(void** a, void** f, void** u) {
    if (a) *a = reinterpret_cast<void*>(&hostAlloc);
    if (f) *f = reinterpret_cast<void*>(&hostFree);
    if (u) *u = nullptr;
}
const HorizonStyle* hostStyle() { return &g_style; }

const HorizonUiMetrics* hostUiMetrics() {
    const ui::MenuMetrics& mm = ui::menuMetrics();
    g_metrics.size = sizeof(HorizonUiMetrics);
    g_metrics.scale = g_style.scale;
    g_metrics.content_scale = static_cast<float>(g_contentPct) / 100.0f;
    if (g_ctx) {
        const ImVec2 d = ImGui::GetIO().DisplaySize;
        g_metrics.display_w = d.x;
        g_metrics.display_h = d.y;
    }
    g_metrics.menu_w = mm.menuW;
    g_metrics.menu_h = mm.menuH;
    g_metrics.page_w = mm.pageW;
    g_metrics.page_h = mm.pageH;
    return &g_metrics;
}

bool layoutModeOn() { return g_layout; }

bool layoutAllowed(std::string* why) {
    // TMNF/TMUF (Competition Patch rules): never take input during a race, so only in the game's menus
    if ((state().game.game & HORIZON_GAME_FOREVER) != 0 && (racing() || game().gameState() != HORIZON_STATE_MAIN_MENU)) {
        if (why) *why = "TMNF/TMUF: game menus only";
        return false;
    }
    if (captureActive()) {
        if (why) *why = "Not during a capture";
        return false;
    }
    return true;
}

void setLayoutMode(bool on, const char* why) {
    if (on == g_layout) return;
    if (on && g_uiOff) return;
    std::string no;
    if (on && !layoutAllowed(&no)) {
        HorizonToast t = {};
        t.size = sizeof(t);
        t.kind = HORIZON_TOAST_INFO;
        t.title = "Edit layout";
        t.text = no.c_str();
        t.flags = HORIZON_TOAST_IMPORTANT; // the answer to a key press: shown now, also while driving
        toastsPush("Horizon", t);
        HLOG("layout: not now (%s)", no.c_str());
        return;
    }
    if (on && g_menu) setMenuOpen(false, "edit layout");
    g_layout = on;
    HLOG("layout: %s (%s)", on ? "on" : "off", why ? why : "");
    if (!on) {
        if (down(VK_ESCAPE)) dinputHoldUntilReleased(VK_ESCAPE);
        KeyCombo k;
        if (parseKey(hotkeyText(g_layoutHotkey), k) && !k.empty() && down(static_cast<int>(k.vk))) dinputHoldUntilReleased(static_cast<int>(k.vk));
        hostConfigSave(true);
    }
}

uint64_t createTextureRgba(uint32_t w, uint32_t h, const void* rgba) {
    auto* dev = static_cast<IDirect3DDevice9*>(gameDevice());
    if (!dev) return 0;
    IDirect3DTexture9* tex = nullptr;
    if (FAILED(dev->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)) || !tex) return 0;
    D3DLOCKED_RECT lr;
    if (FAILED(tex->LockRect(0, &lr, nullptr, 0))) {
        tex->Release();
        return 0;
    }
    const auto* src = static_cast<const unsigned char*>(rgba);
    for (uint32_t y = 0; y < h; y++) {
        unsigned char* row = static_cast<unsigned char*>(lr.pBits) + static_cast<size_t>(y) * lr.Pitch;
        for (uint32_t x = 0; x < w; x++) {
            const unsigned char* px = src + (static_cast<size_t>(y) * w + x) * 4;
            row[x * 4 + 0] = px[2]; // B
            row[x * 4 + 1] = px[1]; // G
            row[x * 4 + 2] = px[0]; // R
            row[x * 4 + 3] = px[3]; // A
        }
    }
    tex->UnlockRect(0);
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(tex));
}

void releaseTexture(uint64_t id) {
    if (id) reinterpret_cast<IDirect3DTexture9*>(static_cast<uintptr_t>(id))->Release();
}
bool menuOpen() { return g_menu && !captureActive(); }

void setMenuOpen(bool open, const char* why) {
    if (open == g_menu) return;
    if (open && g_uiOff) return; // no frames are drawn any more: an open menu would only hold the input
    g_menu = open;
    HLOG("menu: %s (%s)", open ? "open" : "closed", why ? why : "");
    if (!open) {
        // the key that closed it must not reach the game afterwards
        if (down(VK_ESCAPE)) dinputHoldUntilReleased(VK_ESCAPE);
        KeyCombo k;
        if (parseKey(hotkeyText(g_menuHotkey), k) && !k.empty() && down(static_cast<int>(k.vk))) dinputHoldUntilReleased(static_cast<int>(k.vk));
    }
}

HorizonResult menuOpenPluginPage(const std::string& pluginId, const std::string& panelKey) {
    // a capture hides everything: opening the menu now would show it in the photo
    if (captureActive()) return HORIZON_ERR_WRONG_STATE;
    HorizonResult r = HORIZON_OK;
    std::string tab = panelKey;
    if (!tab.empty()) {
        bool found = false;
        for (const ui::PanelView& v : panelViews(pluginId)) found = found || v.key == tab;
        if (!found) {
            r = HORIZON_ERR_INVALID_ARG; // open on Settings anyway, the caller gets told
            tab.clear();
        }
    }
    if (g_menu && ui::pluginPageShown(pluginId)) {
        setMenuOpen(false, "open_page");
        return r;
    }
    ui::showPluginPage(pluginId);
    ui::selectPanelTab(pluginId, tab);
    setMenuOpen(true, "open_page");
    return r;
}

HorizonResult menuSelectPanel(const std::string& pluginId, const std::string& panelKey) {
    if (!panelKey.empty()) {
        bool found = false;
        for (const ui::PanelView& v : panelViews(pluginId)) found = found || v.key == panelKey;
        if (!found) return HORIZON_ERR_INVALID_ARG;
    }
    ui::selectPanelTab(pluginId, panelKey); // the menu stays open or closed; the page shows the panel when drawn
    return HORIZON_OK;
}

// Called at host start (before plugins load): the context exists from then on, fonts come with the device.
void overlayCreateContext() {
    IMGUI_CHECKVERSION();
    ImGui::SetAllocatorFunctions(&hostAlloc, &hostFree, nullptr);
    g_ctx = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    io.ConfigErrorRecoveryEnableAssert = false;
    io.ConfigErrorRecoveryEnableTooltip = false; // no ImGui debug tooltip in the game after a plugin threw
    g_barEnabled = hostSettingInt("bar", profile().valid ? (profile().bar ? 1 : 0) : 1) != 0;
    const std::string key = profile().valid && !profile().menuKey.empty() ? profile().menuKey : std::string("Insert");
    g_menuHotkey = hotkeyAdd("host", "Horizon", "menu", "Open menu", key.c_str(), &menuHotkey, nullptr);
    g_layoutHotkey = hotkeyAdd("host", "Horizon", "layout", "Edit layout", "Ctrl+Insert", &layoutHotkey, nullptr);
    wchar_t env[8] = {};
    if (state().loader == LoaderKind::Test && GetEnvironmentVariableW(L"HORIZON_TEST_MENU", env, 8) && env[0] == L'1') {
        g_menu = true;
        HLOG("menu: open (test program)");
        char page[64] = {};
        if (GetEnvironmentVariableA("HORIZON_TEST_PAGE", page, sizeof(page)) && page[0]) ui::showPage(page); // e.g. "plugin:performance"
    }
    if (state().loader == LoaderKind::Test && GetEnvironmentVariableW(L"HORIZON_TEST_LAYOUT", env, 8) && env[0] == L'1') {
        g_menu = false;
        g_layout = true; // UI screens of layout mode (tests\host_test.cpp layout)
        HLOG("layout: on (test program)");
    }
    // the first-start screen: a new install, or one without display settings yet (tests: only when asked for)
    // once per welcome version, also for players who update (their theme and menu are picked on its cards already)
    g_welcome = ui::welcomeWantedVersion(hostSettingInt("ui.welcomeVersion", 0));
    if (state().loader == LoaderKind::Test) g_welcome = GetEnvironmentVariableW(L"HORIZON_TEST_WELCOME", env, 8) && env[0] == L'1';
    if (g_welcome) HLOG("menu: the first-start screen comes with the first menu open");
    pickTheme();
    fillStyle();
}

HWND overlayWindow() { return g_hwnd; }

void overlayDeviceCreated(void* device, HWND window, void* params) {
    (void)params;
    auto* dev = static_cast<IDirect3DDevice9*>(device);
    ImGui::SetCurrentContext(g_ctx);
    ui::blurRelease(); // made on the old device
    g_blurFailed = false;
    if (g_backends) {
        ImGui_ImplDX9_Shutdown();
        g_backends = false;
    }
    if (!g_hwnd) {
        g_hwnd = window;
        RECT rc = {};
        GetClientRect(window, &rc);
        // UI scale from the monitor the game is on: the device is often made at 640x480 first and reset
        // to the real size later (Sunrise), and the font atlas is built once.
        MONITORINFO mi = {};
        mi.cbSize = sizeof(mi);
        long height = rc.bottom - rc.top;
        if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &mi)) height = std::max(height, mi.rcMonitor.bottom - mi.rcMonitor.top);
        g_screenH = height;
        g_baseScale = ui::baseScaleFor(static_cast<float>(height));
        // the player's content scale (General -> Display, Ctrl + wheel) on top: 90 % by default at 1440p and up
        g_contentPct = contentPctWanted();
        const float scale = effectiveScale(g_contentPct); // fitted to the window (small windows: smaller)
        pickTheme(); // the fonts are the theme's
        ui::setBundledFontReader(&bundledFont);
        ui::loadFonts(scale);
        ui::applyStyle(scale);
        fillStyle();
        ImGui_ImplWin32_Init(window);
        g_origProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&wndProc)));
        hotkeysDetectExternal();
        // Forever: the hold-back only now, when Competition Patch is known (with it: nothing is hooked)
        const GameAdapter::InputBlock block = game().directInputBlock();
        if (block == GameAdapter::InputBlock::Late) dinputInstall();
        else if (block == GameAdapter::InputBlock::None) HLOG("input: DirectInput not touched on this game (Competition Patch rule)");
        cursorGateInstall();
        HLOG("overlay: ready on window %p (%ldx%ld, UI scale %.2f of %.2f x %d%%, menu %d%% of the screen); menu key %s, layout key %s",
             static_cast<void*>(window), rc.right - rc.left, rc.bottom - rc.top, scale, g_baseScale, g_contentPct, menuSizePct(),
             hotkeyText(g_menuHotkey).c_str(), hotkeyText(g_layoutHotkey).c_str());
    }
    g_backends = ImGui_ImplDX9_Init(dev);
    g_lost = false;
    // The menu's pictures belong to the device they were made on. Sunrise (Win10 repack, with its d3d9.dll proxy)
    // makes a second device 0.1 s after the first; pictures of the first one made the menu draw nothing there and
    // kept the input held back, so the game looked frozen until the menu was closed again.
    static int s_devices = 0;
    if (s_devices++ > 0) HLOG("overlay: a new device: the menu's pictures are made again on it");
    texturesLoad();
}

void overlayBeforeReset() {
    ui::blurRelease(); // its render targets are D3DPOOL_DEFAULT: a Reset fails (and a fullscreen toggle hangs) while they live
    if (!g_backends) return;
    ImGui::SetCurrentContext(g_ctx);
    ImGui_ImplDX9_InvalidateDeviceObjects();
    g_lost = true;
}

void overlayAfterReset(bool ok) {
    if (!g_backends) return;
    g_lost = !ok;
}

void overlayFrame(void* device) {
    auto* dev = static_cast<IDirect3DDevice9*>(device);
    if (!state().mainThread) {
        state().mainThread = GetCurrentThreadId();
        HLOG("overlay: first frame on thread %lu (the game's thread from now on)", state().mainThread);
    }
    // game work first: state, events, queued plugin calls
    game().frame();
    eventsFrame();
    pluginsRunQueued();
    bridgeDeliver();
    const bool pluginCaptureNow = (hostFlagsAll() & HORIZON_HOST_FLAG_CAPTURE) != 0;
    toastsStep(captureActive() || pluginCaptureNow || photoHide());
    // Competition Patch loaded after the start (checked at most once a second): from now on the host treats it as
    // loaded (no input touched, solo-only plugins pause while a run goes)
    if (inputHandsOff() && !state().competitionPatch) state().competitionPatch = true;
    if (!g_backends || g_lost || !g_ctx) {
        g_uiLive = false;
        return;
    }
    if (g_uiOff) {
        // the UI is off after repeated errors; game work and plugin events above keep running
        g_uiLive = false;
        dinputSetBlocked(false, false);
        dinputSetCtrlKeys({});
        setCursorHeld(false);
        return;
    }
    ImGui::SetCurrentContext(g_ctx);
    // modules switched on in the menu last frame: loaded now, outside the ImGui frame
    pluginsLoadPending();
    // content scale: Ctrl + wheel in the menu, or the slider on General
    if (const LONG steps = InterlockedExchange(&g_wheelSteps, 0)) {
        const int pct = std::max(80, std::min(125, g_contentPct + 5 * static_cast<int>(steps)));
        hostSetSettingInt("ui.content_scale", pct);
        g_reloadFonts = true;
    }
    // a new content scale, or a window size the menu no longer fits (Reset, resize): fonts again
    g_reloadFonts = false;
    applyContentScale(false);
    if (g_reloadIcons) {
        g_reloadIcons = false;
        texturesReloadPluginIcons();
    }
    const bool fg = foreground();
    hotkeysPoll(fg, keyboardCaptured() && ImGui::GetIO().WantTextInput, g_menu);
    static bool s_escPrev = false;
    const bool esc = down(VK_ESCAPE);
    if (g_menu && fg && esc && !s_escPrev && !keyCaptureActive()) {
        // ui::drawMenu closes on Esc itself; this keeps the press from the game
        dinputHoldUntilReleased(VK_ESCAPE);
    }
    if (g_layout && fg && esc && !s_escPrev && !keyCaptureActive()) setLayoutMode(false, "Esc");
    s_escPrev = esc;
    // TMNF/TMUF: a race started (or a capture began) while the layout was being edited: hand the input back
    if (g_layout && !layoutAllowed(nullptr)) setLayoutMode(false, "a race started");
    pluginsPrePresent(dev);

    if (captureActive()) {
        g_uiLive = false;
        dinputSetBlocked(false, false);
        dinputSetCtrlKeys({});
        setCursorHeld(false);
        g_barShown = false;
        g_panelsShown = false;
        g_pluginWinShown = false;
        g_searchBarShown = false;
        g_pluginInput = g_pluginClicks = false;
        hostConfigSave(false);
        pluginsSaveSettings(false);
        return;
    }
    const bool photo = photoHide() && !g_menu;                                    // photo mode, the menu closed
    const bool pluginCapture = (hostFlagsAll() & HORIZON_HOST_FLAG_CAPTURE) != 0 || photo; // a plugin takes a photo/video
    const bool top = g_barEnabled && !pluginCapture && fg && mouseAtTop();
    bool anyOverlay = panelsWantFrame(g_menu) || ui::anyPluginWindowOpen();
    for (auto& up : plugins())
        if (up->running && up->enabled && up->drawOverlay) anyOverlay = true;
    const bool toasts = !pluginCapture && toastsVisible();
    const bool searchBar = !pluginCapture && !g_menu && !g_layout && browserSearchBarWanted();
    const bool barHover = searchBar && browserSearchBarHovered();
    const bool need = g_menu || g_layout || g_barShown || top || anyOverlay || toasts || searchBar;
    // a plugin's own window over the game (the track editor's tools): Horizon's pointer only while it is over it
    g_pluginInput = need && !pluginCapture && !g_menu && (hostFlagsAll() & HORIZON_HOST_FLAG_INPUT) != 0;
    dinputSetCtrlKeys(g_pluginInput && game().directInputBlock() != GameAdapter::InputBlock::None ? hotkeysWithCtrl() : std::vector<unsigned>());
    g_pluginClicks = g_pluginInput && (hostFlagsAll() & HORIZON_HOST_FLAG_CLICKS) != 0;
    const bool toolHover = g_pluginInput && ImGui::GetIO().WantCaptureMouse;
    // the game's DirectInput (nothing with Competition Patch): the keyboard while Horizon has it, the mouse while
    // the pointer is Horizon's: the menu, layout mode, the bar from the frame the pointer touches the top edge (the
    // bar slides in from then on), the pointer over a module window. TMNF/TMUF draw their own pointer from the
    // mouse's movement: it moved under Horizon's, and clicks in the menu reached the game (2026-12-06).
    const GameAdapter::InputBlock block = game().directInputBlock();
    if (!need) g_pluginWinShown = false; // no window drawn this frame: none of them has the keyboard
    if (!searchBar) g_searchBarShown = false;
    const bool pointerOurs = need && (g_menu || g_layout || g_barShown || top || barHover || toolHover || (g_pluginWinShown && ImGui::GetIO().WantCaptureMouse));
    dinputSetBlocked(block != GameAdapter::InputBlock::None && keyboardCaptured(), block != GameAdapter::InputBlock::None && pointerOurs,
                     block != GameAdapter::InputBlock::None && g_pluginClicks);
    // nobody else moves the Windows pointer while Horizon's is drawn (MouseDrawCursor below); the game also gets no
    // WM_MOUSEMOVE while the pointer is Horizon's (every game whose input is held, see g_mouseMovesHeld)
    setCursorHeld(need && (g_menu || g_layout || g_barShown || top || g_pluginWinShown || barHover || toolHover),
                  block != GameAdapter::InputBlock::None && pointerOurs);
    if (!need) {
        // no ImGui frame: what the window procedure handed it meanwhile would pile up and play back when the next
        // frame runs (clicks in the game that close the menu the moment it opens again)
        g_uiLive = false;
        ImGui::GetIO().ClearEventsQueue();
        panelsBeginFrame();
        g_panelsShown = false;
        hostConfigSave(false);
        pluginsSaveSettings(false);
        return;
    }
    if (!g_uiLive) resumeInput();
    g_uiLive = true;
    ImGui_ImplDX9_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    ImGui::GetIO().MouseDrawCursor = g_menu || g_layout || g_barShown || g_pluginWinShown || barHover || toolHover;
    {
        // ABI 1.9: the menu's glass for plugins (read every frame)
        float bw = 0.0f, bh = 0.0f;
        const unsigned long long tex = ui::blurTexture(&bw, &bh);
        const bool blur = blurSetting();
        g_style.menu_flags = (ui::menuFullscreen(menuModeSetting(), ui::theme()) ? HORIZON_MENU_FULLSCREEN : 0u) | (blur ? HORIZON_MENU_BLUR : 0u);
        g_style.menu_blur = g_menu && blur && tex ? reinterpret_cast<void*>(static_cast<uintptr_t>(tex)) : nullptr;
        g_style.menu_blur_w = g_style.menu_blur ? bw : 0.0f;
        g_style.menu_blur_h = g_style.menu_blur ? bh : 0.0f;
        g_style.menu_tint.a = ui::tokens().menuTint.a; // the player's Background, also when it changed this frame
        // ABI 1.10: the player's widget background (General), as the host's widget boxes use it
        const int wo = hostSettingInt("widgets.opacity", 65);
        g_style.widget_alpha = static_cast<float>(wo < 20 ? 20 : wo > 100 ? 100 : wo) / 65.0f;
    }
    pluginsDrawOverlays();
    if (photo) hideWindowsSoFar();
    if (g_testFault) {
        // tests\host_test.cpp: host code throws inside an open window, as a broken host draw would
        g_testFault = false;
        ImGui::Begin("##hz-test-fault");
        ImGui::PushID("fault");
        throw std::runtime_error("test fault");
    }
    panelsBeginFrame();
    PanelsFrame pf;
    pf.layout = g_layout;
    pf.iconsClickable = !racing(); // a minimised widget's edge icon only takes a click outside a race
    if (!g_menu && !photo) g_panelsShown = panelsDrawWindows(pf);
    else if (photo) g_panelsShown = false;
    if (g_layout) panelsDrawLayout();
    // the search bar over the game's replay list (TMNF/TMUF), under Horizon's own windows
    g_searchBarShown = searchBar && !photo && browserSearchDrawBar();
    const ui::Model model = buildModel();
    static ui::Actions actions = makeActions();
    bool openMenu = false;
    g_barShown = g_barEnabled && !pluginCapture && !g_layout ? ui::drawBar(model, actions, top, g_menu, &openMenu) : false;
    if (openMenu) setMenuOpen(true, "the bar");
    if (g_menu) {
        bool open = true;
        ui::drawMenu(model, actions, &open);
        if (!open) setMenuOpen(false, "the menu");
        pf.menuOpen = true;
        // above the window menu, to be moved and set up there (widgets under the fullscreen one); not over the first-start screen (2026-11-27: Records showed over it
        // in the game's main menu)
        g_panelsShown = g_welcome ? false : panelsDrawWindows(pf);
    }
    g_pluginWinShown = photo ? false : ui::drawPluginWindows(model, actions); // free plugin windows, above the menu and the dim layer
    if (toasts) toastsDraw();
    ImGui::EndFrame();
    ImGui::Render();
    render(dev);
    hostConfigSave(false);
    pluginsSaveSettings(false);
}

namespace {
bool sehRecover(const ImGuiErrorRecoveryState* s) {
    __try {
        ImGui::ErrorRecoveryTryToRecoverState(s);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool sehEndFrame() {
    __try {
        ImGuiContext& g = *ImGui::GetCurrentContext();
        if (g.WithinFrameScope) {
            ImGui::ErrorRecoveryTryToRecoverState(&g.StackSizesInNewFrame);
            ImGui::EndFrame(); // nothing rendered this frame; the next NewFrame starts clean
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
} // namespace

bool imguiGuardedCall(bool (*call)(void*), void* ctx) {
    ImGuiContext* c = ImGui::GetCurrentContext();
    if (!c || !c->WithinFrameScope) return call(ctx);
    ImGuiErrorRecoveryState before;
    ImGui::ErrorRecoveryStoreState(&before);
    if (call(ctx)) return true;
    if (!sehRecover(&before)) HERR("overlay: ImGui state not repaired after a plugin error");
    return false;
}

void overlayAfterFault(bool giveUp) {
    HERR("overlay: error while drawing: menu closed, input back to the game%s",
         giveUp ? "; Horizon UI off until the next start" : "");
    // first the input: the game must never stay frozen behind a menu that is no longer drawn
    g_menu = false;
    g_layout = false;
    g_barShown = g_panelsShown = g_pluginWinShown = g_searchBarShown = g_pluginInput = g_pluginClicks = false;
    for (bool& s : g_swallowed) s = false;
    dinputSetBlocked(false, false);
    dinputSetCtrlKeys({});
    setCursorHeld(false);
    if (giveUp) g_uiOff = true;
    if (g_ctx) {
        ImGui::SetCurrentContext(g_ctx);
        if (!sehEndFrame()) {
            HERR("overlay: ImGui frame not repaired: Horizon UI off until the next start");
            g_uiOff = true;
        }
    }
    HorizonToast t = {};
    t.size = sizeof(t);
    t.kind = HORIZON_TOAST_ERROR;
    t.title = g_uiOff ? "Horizon menu off" : "Menu closed";
    t.text = g_uiOff ? "After an error. Back after a restart." : "After an error. Details in the log.";
    toastsPush("Horizon", t);
}

} // namespace horizon

// Test program only (tests\host_test.cpp). action 1: the next frame throws in host code; 2: open the menu;
// 3: close the menu; 0: state. Returns bits 1 = menu open, 2 = layout mode, 4 = game input held back,
// 8 = Horizon UI off, 16 = SetCursorPos held, 32 = the game's DirectInput mouse held, 64 = an ImGui frame ran at the
// last Present. -1 in a game.
extern "C" __declspec(dllexport) int __cdecl HorizonHost_TestOverlayFault(int action) {
    using namespace horizon;
    if (state().loader != LoaderKind::Test) return -1;
    if (action == 1) g_testFault = true;
    if (action == 2) setMenuOpen(true, "test program");
    if (action == 3) setMenuOpen(false, "test program");
    return (g_menu ? 1 : 0) | (g_layout ? 2 : 0) | (dinputBlocked() ? 4 : 0) | (g_uiOff ? 8 : 0) |
           (InterlockedCompareExchange(&g_cursorHeld, 0, 0) ? 16 : 0) | (dinputMouseBlocked() ? 32 : 0) | (g_uiLive ? 64 : 0);
}

// ---- for mods that are not plugins (TMVS): stable C exports, see docs/plugin-abi.md -------------
// Bits: 1 = menu open, 2 = bar visible, 4 = a detached panel visible, 8 = layout mode ("Edit layout");
// 0 = nothing of Horizon on screen.
extern "C" __declspec(dllexport) uint32_t __cdecl HorizonHost_GetUiState(void) {
    using namespace horizon;
    if (captureActive() || g_uiOff) return 0;
    return (g_menu ? 1u : 0u) | (g_barShown ? 2u : 0u) | (g_panelsShown ? 4u : 0u) | (g_layout ? 8u : 0u);
}

// active != 0: draw nothing, take no input. Last call wins; call it every frame while capturing
// (it ends by itself 10 s after the last call with active != 0).
extern "C" __declspec(dllexport) void __cdecl HorizonHost_SetCaptureActive(int active) {
    using namespace horizon;
    g_captureLast = GetTickCount64();
    const LONG v = active ? 1 : 0;
    if (InterlockedExchange(&g_captureOn, v) != v) HLOG("capture: %s (HorizonHost_SetCaptureActive)", v ? "on, Horizon UI hidden" : "off");
}

// ABI minor 10, for mods next to the host (TMVS standalone): photo mode on/off. Every widget, panel, the bar and toasts
// leave the screen while it is on and the menu is closed. Heartbeat: call it every frame; it ends 10 s after the last call.
extern "C" __declspec(dllexport) void __cdecl HorizonHost_SetPhotoMode(int on) {
    using namespace horizon;
    g_photoLast = GetTickCount64();
    const LONG v = on ? 1 : 0;
    if (InterlockedExchange(&g_photoOn, v) != v) HLOG("photo mode: %s (HorizonHost_SetPhotoMode)", v ? "on, widgets hidden" : "off");
}

extern "C" __declspec(dllexport) uint32_t __cdecl HorizonHost_Version(void) { return horizon::kHostVersionNum; }

// For mods that draw their own menu (TMVS): the game picture in the back buffer right now, blurred like the Horizon menu's
// glass. Call it on the render thread, outside BeginScene/EndScene, right before drawing the menu (later the back buffer
// holds the menu itself). Returns the IDirect3DTexture9* (a quarter of the back buffer, *w x *h; valid until the next
// call or the next Reset; do not Release it), NULL when the player has Blur off or the device cannot. Draw it over the
// whole screen, then a tint (Stadium rgba(6,12,16,.62), Exchange rgba(20,20,20,.60)). See docs/plugin-abi.md.
extern "C" __declspec(dllexport) void* __cdecl HorizonHost_BlurNow(void* device, int* w, int* h) {
    using namespace horizon;
    if (w) *w = 0;
    if (h) *h = 0;
    if (!device || g_uiOff || !blurSetting() || !ui::blurUpdate(device)) return nullptr;
    float bw = 0.0f, bh = 0.0f;
    const unsigned long long tex = ui::blurTexture(&bw, &bh);
    if (w) *w = static_cast<int>(bw);
    if (h) *h = static_cast<int>(bh);
    return reinterpret_cast<void*>(static_cast<uintptr_t>(tex));
}

// ABI minor 13, for mods that make videos and photos (TMVS): draws the widgets the player chose for them ("Show in videos" /
// "Show in photos", HORIZON_PANEL_VIDEO) into target (an IDirect3DSurface9 render target), into its rect x, y, w, h (the
// part the picture shows). kind: 1 a video's frame, 2 a photo. time_ms: the video's clock (ms; -1 for a photo). The game's
// thread, outside or inside BeginScene/EndScene; the device's states and render targets are as before afterwards. Returns
// how many widgets were drawn (0 none chosen or none on a map), -1 when nothing can be drawn now.
extern "C" __declspec(dllexport) int __cdecl HorizonHost_DrawVideoWidgets(void* device, void* target, int x, int y, int w, int h, int kind, int time_ms) {
    return horizon::drawVideoWidgets(static_cast<IDirect3DDevice9*>(device), static_cast<IDirect3DSurface9*>(target), x, y, w, h, kind, time_ms, false);
}
// Host 0.4.3: the same for a part of a larger picture (a hi-res photo's tile): the widgets laid out on a picture w x h
// whose top left corner is at x, y of the target (outside it too); only what falls on the target is drawn.
extern "C" __declspec(dllexport) int __cdecl HorizonHost_DrawVideoWidgetsPart(void* device, void* target, int x, int y, int w, int h, int kind, int time_ms) {
    return horizon::drawVideoWidgets(static_cast<IDirect3DDevice9*>(device), static_cast<IDirect3DSurface9*>(target), x, y, w, h, kind, time_ms, true);
}

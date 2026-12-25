// Horizon Host internals shared by the host's modules.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "horizon_plugin.h"

struct IDirect3DDevice9;

namespace horizon {

constexpr const char* kHostVersion = "0.4.6";
constexpr unsigned kHostVersionNum = (0u << 16) | (4u << 8) | 6u; // HorizonHost_Version: (major<<16)|(minor<<8)|patch

enum class LoaderKind : uint32_t { Legacy = 1, TMLoader = 2, Test = 3 };

// ------------------------------------------------------------------ log (log.cpp)
void logOpen(const std::wstring& folder, int keep);
void logLine(int level, const char* owner, const char* fmt, ...);
void logLineV(int level, const char* owner, const char* fmt, va_list ap);
std::wstring logFilePath();
struct LogEntry {
    int level;
    std::string text;
};
// Copies the last lines into out if the log changed since 'seen' (returns the new counter).
unsigned logSnapshot(unsigned seen, std::vector<LogEntry>& out);

#define HLOG(...) ::horizon::logLine(HORIZON_LOG_INFO, "host", __VA_ARGS__)
#define HWARN(...) ::horizon::logLine(HORIZON_LOG_WARN, "host", __VA_ARGS__)
#define HERR(...) ::horizon::logLine(HORIZON_LOG_ERROR, "host", __VA_ARGS__)

// ------------------------------------------------------------------ game identity (gameid.cpp)
struct GameIdentity {
    bool supported = false;
    uint32_t game = 0;            // HORIZON_GAME_* bit
    std::string name;             // "TrackMania Nations ESWC"
    std::string version;          // "0.1.7.9 (unofficial 1.80)"
    std::string sha256;        // of the untouched exe, also when the running one has the 4 GB flag
    bool largeAddress = false; // the exe file has the large address flag set (exe_known.h)
    uint32_t timestamp = 0;
    uintptr_t base = 0;
    std::wstring exePath, exeFolder;
    std::string why;              // why unsupported
    uint32_t variant = 0;         // HORIZON_VARIANT_* (Forever: Nations or United)
    std::wstring installFolder;   // Forever: the game's install folder (Packs\), trailing backslash; "" unknown
    std::string variantWhy;       // how variant was found (log)
};
GameIdentity identifyGame(bool testMode);

// ------------------------------------------------------------------ state (main.cpp)
// A mod in the process that is not a Horizon plugin (menu "Other mods").
struct OtherMod {
    std::string name, version, file, kind, keys, note;
};

struct HostState {
    LoaderKind loader = LoaderKind::Legacy;
    bool safeMode = false;
    std::string safeWhy;
    bool active = false;          // host running (exe known)
    GameIdentity game;
    std::wstring baseFolder;      // folder of host.dll (profile.json, plugins\), trailing backslash
    std::wstring dataRoot;        // settings\, logs\, data\ live here, trailing backslash
    DWORD mainThread = 0;
    std::string profileName;
    std::vector<std::string> notes; // shown in the menu's About page
    bool competitionPatch = false;  // TMCompPatch.dll loaded (Forever)
    bool tmvsLoaded = false;
    bool chainPresent = false;      // dinput8.chain.dll next to the Legacy Loader
    bool chainIsAutosave = false;   // ... and it is the eswc-autosave loader
    std::vector<OtherMod> otherMods;
    HorizonGameInfo info = {};
    // backing storage of info's strings
    std::string infoGameFolder, infoUserFolder, infoLanguage, infoInstallFolder;
};
HostState& state();
void setHostModule(HMODULE m);

// ------------------------------------------------------------------ game adapters (game/*.cpp)
class GameAdapter {
public:
    virtual ~GameAdapter() = default;
    virtual const char* name() const = 0;
    virtual void install() {}                 // host init, game thread
    virtual void frame() {}                   // once per frame on the game thread, before plugins draw
    virtual HorizonGameState gameState() { return HORIZON_STATE_UNKNOWN; }
    virtual int isOnline() { return 0; }
    virtual bool onlineKnown() const { return true; } // false: solo-only plugins stay gated (Forever for now)
    virtual bool raceRunning() { return false; }
    virtual void* engine(uint32_t /*which*/) { return nullptr; }
    virtual HorizonResult playMapFile(const char* /*path*/, uint32_t /*flags*/) { return HORIZON_ERR_NOT_SUPPORTED; }
    virtual HorizonResult returnToMenu() { return HORIZON_ERR_NOT_SUPPORTED; }
    // ABI 1.6 play_map_file with HORIZON_PLAY_ADD_GHOST: HORIZON_OK (drives now), HORIZON_OK_GHOST_AT_RESTART or an error
    virtual HorizonResult addRaceGhost(const char* /*path*/) { return HORIZON_ERR_NOT_SUPPORTED; }
    // save_replay: the run's replay without dialogs. stem "" = the game's default name. pathOut: the file
    // written (UTF-8), why: a short reason when not OK. Game thread.
    virtual HorizonResult saveReplay(const std::wstring& /*stem*/, std::string* /*pathOut*/, std::string* why) {
        if (why) *why = "not supported for this game";
        return HORIZON_ERR_NOT_SUPPORTED;
    }
    // Where the host holds back the game's DirectInput keyboard and mouse while it has them: Full (legacy games,
    // installed at start), Late (Forever without Competition Patch, installed when the device exists), None
    // (Forever with Competition Patch: nothing hooked).
    enum class InputBlock { None, Late, Full };
    virtual InputBlock directInputBlock() const { return InputBlock::Full; }
    virtual std::string status() const { return std::string(); } // one line for the About page
};
GameAdapter* makeEswcAdapter();
GameAdapter* makeSunriseAdapter();
GameAdapter* makeOriginalAdapter();
GameAdapter* makeForeverAdapter();
GameAdapter* makeNullAdapter();
GameAdapter& game();
void setGame(GameAdapter* adapter);
const char* gameStateText(int s);

// ------------------------------------------------------------------ events (events.cpp)
void eventsInit();
// Fills is_online and map, then delivers e to every subscribed, running, not gated plugin.
void dispatchEvent(HorizonEvent& e);
// Current map (MAP_LOADED fills it), strings owned here.
void setCurrentMap(const HorizonMapInfo* map);
const HorizonMapInfo* currentMap();
// Called once a frame by the overlay: online/state changes become events.
void eventsFrame();
bool isOnlineNow();
bool runGate(); // Competition Patch present and a run going

// ------------------------------------------------------------------ plugins (plugins.cpp)
void pluginsReadProfile(); // profile.json (before the overlay context: menu key, bar)
void pluginsLoadAll();
void pluginsShutdownAll();
void pluginsDrawOverlays();
void pluginsDeviceCreated(void* device, void* params);
void pluginsAdjustParams(void* params);
void pluginsBeforeReset(void* device);
void pluginsAfterReset(void* device, long hr);
void pluginsPrePresent(void* device);
void pluginsPostPresent(void* device, long hr);
void pluginsDeliver(const HorizonEvent& e);
void pluginsRunQueued();              // RunOnGameThread queue (end of frame)
void pluginsSaveSettings(bool force); // dirty settings to disk
size_t pluginCount();

// ------------------------------------------------------------------ host settings + hotkeys (hostcfg.cpp)
void hostConfigLoad();
std::string hostSetting(const std::string& key, const std::string& fallback);
int hostSettingInt(const std::string& key, int fallback);
void hostSetSetting(const std::string& key, const std::string& value);
void hostSetSettingInt(const std::string& key, int value);
void hostConfigSave(bool force);
// No settings\host.json existed at this start (a new install): first-start defaults apply.
bool hostConfigNewInstall();
// Some host.json key (this game's or the shared one) starts with prefix ("ui.": the player set display options).
bool hostSettingsHavePrefix(const std::string& prefix);
// The shared setup (docs/shared-setup.md): one setup for every game install of this Windows user.
struct Plugin;
// settings\<id>.json, or the shared folder's <id>.json while the shared setup is on (modules made for every game).
std::wstring pluginSettingsPath(const Plugin& p, bool* shared);
struct SetupStatus {
    bool available = false;     // a shared folder exists for this user (not in the test program)
    bool wanted = false;        // the switch (setup.shared)
    bool active = false;        // what this start uses
    bool restartNeeded = false; // switched, copied, reset or imported since the start
    std::wstring folder;        // ...\Horizon Client\ (shared\, setups\)
    std::vector<std::string> exports; // setups\*.json, newest first
};
SetupStatus setupStatus();
bool setupSetShared(bool on);  // applies after a restart; the first switch-on copies this game's setup
bool setupCopyFromGame();      // this game's own setup becomes the shared one
bool setupReset();             // the shared setup back to the defaults
bool setupExport(std::string& fileName, std::string& err); // setups\setup-<time>.json
bool setupImport(const std::string& fileName, std::string& err);
// Hotkeys: owner "host" or a plugin id.
int hotkeyAdd(const std::string& owner, const std::string& ownerName, const std::string& action, const std::string& name,
              const char* defaultKey, void (*callback)(void*), void* user);
std::string hotkeyText(int handle);
bool hotkeyRebind(int handle, const std::string& text);
void hotkeysPoll(bool foreground, bool typing, bool menuOpen); // fires callbacks
std::vector<unsigned> hotkeysWithCtrl(); // the keys (virtual-key codes) of the plugins' Ctrl shortcuts
void hotkeysRemoveOwner(const std::string& owner);
struct HotkeyRow {
    int handle;
    std::string owner, ownerName, name, key, conflict;
};
std::vector<HotkeyRow> hotkeyRows();
void hotkeysDetectExternal();
// Window key messages: a navigation key from the number pad (NumLock off: Num0 = Insert) is not the
// navigation key itself, so it never fires a hotkey bound to Insert/Home/... (TM's cameras use the pad).
void hotkeysKeyMessage(UINT msg, WPARAM vk, LPARAM lparam);
// Key capture for rebinding in the menu.
void keyCaptureBegin(int handle);
bool keyCapturePoll(int handle, std::string& out);
bool keyCaptureActive();

// ------------------------------------------------------------------ D3D9 (d3dhook.cpp) and overlay (overlay.cpp)
void d3dInstall();
void overlayCreateContext();
void texturesLoad(); // logo, plugin and other-mod icons (textures.cpp), after the device exists
void texturesReloadPluginIcons(); // after the icon style changed (host.json "ui.icon_alt"), between frames
void* gameDevice();
void overlayDeviceCreated(void* device, HWND window, void* params);
HWND overlayWindow(); // the game window the device was made for (nullptr before)
void overlayBeforeReset();
void overlayAfterReset(bool ok);
void overlayFrame(void* device); // in Present, before the call on
// An exception left overlayFrame (host code; plugin calls are caught one by one). Closes the menu and
// layout mode, gives the game its keyboard and mouse back and repairs the ImGui frame. giveUp: the third
// time; the Horizon UI stays off until the next start and takes no input.
void overlayAfterFault(bool giveUp);
// Runs a guarded plugin draw (call returns false when the plugin threw). When it threw, the ImGui stacks
// go back to how they were before the call (open windows, IDs, style, fonts). Game thread.
bool imguiGuardedCall(bool (*call)(void*), void* ctx);
bool menuOpen();
void setMenuOpen(bool open, const char* why);
// ABI minor 3 open_page: menu on the plugin's page (and panel tab), or closed again when it already shows it.
HorizonResult menuOpenPluginPage(const std::string& pluginId, const std::string& panelKey);
// select_panel (ABI 1.9): the panel ("" Settings) the plugin's page shows, menu left as it is.
HorizonResult menuSelectPanel(const std::string& pluginId, const std::string& panelKey);
void* imguiContext(); // the screen's context, or during HorizonHost_DrawVideoWidgets the video frame's
// ABI 1.13: the video frame or photo being drawn into (HorizonHost_DrawVideoWidgets), NULL at any other time.
const HorizonVideoFrame* hostVideoFrame();
void imguiAllocators(void** allocFn, void** freeFn, void** user);
const HorizonStyle* hostStyle();
const HorizonUiMetrics* hostUiMetrics(); // ABI minor 4
// Layout mode ("Edit layout"): every widget gets a frame to move, resize, minimise and hide.
bool layoutModeOn();
// why: a short reason when it may not start now (TMNF/TMUF during a race).
bool layoutAllowed(std::string* why);
void setLayoutMode(bool on, const char* why);
uint64_t createTextureRgba(uint32_t w, uint32_t h, const void* rgba); // game thread
void releaseTexture(uint64_t id);

// ------------------------------------------------------------------ input (dinput.cpp)
void dinputInstall(); // once
// Competition Patch is loaded (seen at device creation, or TMCompPatch.dll found later, checked at most once a
// second): true for good, Horizon then does nothing with the game's keyboard (DirectInput slots put back, no
// window key message held back or made). The first true call logs it and unhooks. Any thread, cheap.
bool inputHandsOff();
// While set, the game's DirectInput keyboard / mouse reads return nothing (releases of held keys still pass).
void dinputSetBlocked(bool keyboard, bool mouse, bool clicks = false); // clicks: only the left mouse button
bool dinputBlocked();
bool dinputMouseBlocked();
void dinputSetCtrlKeys(const std::vector<unsigned>& vks); // the game doesn't get these while Ctrl is down; empty: gets all
void dinputHoldUntilReleased(int vk); // keeps one key away from the game until it is released

// ------------------------------------------------------------------ helpers (inlinehook.cpp)
struct InlineHook {
    uintptr_t link;
    unsigned char prologue[12];
    size_t length; // whole instructions, >= 5, no relative operands
    const char* name;
    void* trampoline;
};
uintptr_t rebase(uintptr_t link);
bool installInlineHook(InlineHook& h, void* detour);
bool writePointer(void** slot, void* value);
bool readPointer(const void* address, void** out);
void describeAddress(const void* address, char* out, size_t size);
// diag.cpp: what a report needs when memory runs out (log only)
void diagInstall(bool oldGame);
void diagDevice(IDirect3DDevice9* dev); // the game's device, once
void diagFrame(IDirect3DDevice9* dev);  // its thread, every frame
bool patchImport(HMODULE module, const char* dll, const char* function, void* replacement, void** originalOut);

// ------------------------------------------------------------------ online fix, ESWC, Original, Sunrise (onlinefix.cpp)
// iatSlot: link address of the exe's HttpOpenRequestA import slot. Sunrise also gives its InternetConnectA and
// InternetCloseHandle slots: its master names then go to the master's IP address with the Host header kept.
void onlineFixInstall(uintptr_t exeBase, uintptr_t iatSlot, uintptr_t iatConnect = 0, uintptr_t iatClose = 0);

// ------------------------------------------------------------------ keep bindings, Sunrise and Original (keepbindings.cpp)
// The game resets all input bindings when it loads the profiles at start; this redirects that one call to the
// defaults pass (keepbindings_sites.h). Before the profiles are loaded; logs what it did. original: TM Original, else
// TM Sunrise.
bool keepBindingsInstall(uintptr_t exeBase, bool original);

// ------------------------------------------------------------------ fast track lists, TMNF (game/trackindex.cpp)
// Host setting TrackIndex: 0 off (nothing hooked), 1 on (default since 0.4.2, also when the key is missing), 2 measure
// only. Start: Forever adapter install (reads the setting, opens the index in the background). Frame: game thread,
// hooks in on the first frame without Competition Patch, out again when it shows up.
void trackIndexStart();
void trackIndexFrame();
int trackIndexMode();
int trackIndexSetting(); // the saved setting as a mode (0, 1, 2), for this start or the next one
std::string trackIndexStatus();

// ------------------------------------------------------------------ search in the track and replay lists, TMNF/TMUF (game/browsersearch.cpp)
// Host setting BrowserSearch: 1 on (default, also when the key is missing), 0 off. Start: Forever adapter install.
// Frame: game thread; hooks in on the first frame without Competition Patch, out again when it shows up or the
// setting goes off. KeyMessage: the window procedure ('/' opens the replay search).
void browserSearchStart();
void browserSearchFrame();
void browserSearchKeyMessage(unsigned msg, uintptr_t w, intptr_t l);
void browserSearchSetOn(bool on); // the menu switch: saved, applied now
int browserSearchSetting();        // 1 on, 0 off
void browserSearchSetOrder(bool replays, bool newest); // the list order (replays now, tracks when next built)
int browserSearchOrder(bool replays); // 1 newest first, 0 by name (the game's)
// The search bar over the replay list's title (overlay.cpp, inside the ImGui frame): Wanted = it shows this frame
// (an ImGui frame is needed), Draw = draws it (true when drawn), Hovered = the pointer was over it last frame.
bool browserSearchBarWanted();
bool browserSearchDrawBar();
bool browserSearchBarHovered();
std::string browserSearchStatus();

} // namespace horizon

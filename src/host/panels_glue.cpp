// Horizon's hooks for horizon-ui-core's panels: its Plugin objects as panel owners, host.json, the log, the game
// state and the SEH-guarded call into a plugin's draw function. Plus the test program's exports.
#include "host/crashnote.h"
#include "host/panels.h"

#include <windows.h>

#include "host/host.h"
#include "host/plugins.h"
#include "imgui.h"

namespace horizon {
namespace {

Plugin* plugin(const ui::PanelOwner* o) { return reinterpret_cast<Plugin*>(const_cast<ui::PanelOwner*>(o)); }
ui::PanelOwner* owner(Plugin* p) { return reinterpret_cast<ui::PanelOwner*>(p); }

ui::PanelOwnerInfo ownerInfo(const ui::PanelOwner* o) {
    ui::PanelOwnerInfo i;
    const Plugin* p = plugin(o);
    if (!p) return i;
    i.id = p->id;
    i.name = p->name;
    i.minW = p->manifest.uiMinW;
    i.minH = p->manifest.uiMinH;
    i.prefW = p->manifest.uiPrefW;
    i.prefH = p->manifest.uiPrefH;
    return i;
}

ui::PanelOwnerState ownerState(const ui::PanelOwner* o) {
    const Plugin* p = plugin(o);
    if (!p) return ui::PanelOwnerState{};
    return ui::PanelOwnerState{p->running, p->enabled, pluginGated(p)};
}

struct PanelCall {
    HorizonPanelDrawFn fn;
    void* user;
};
bool sehPanel(void* c) {
    PanelCall* pc = static_cast<PanelCall*>(c);
    __try {
        pc->fn(pc->user);
        return true;
    } __except (noteCrash(GetExceptionInformation())) {
        return false;
    }
}
// a throw closes what the panel left open on the ImGui stacks, so the host's window still ends cleanly
bool callDraw(const ui::PanelOwner*, HorizonPanelDrawFn fn, void* user) {
    PanelCall c{fn, user};
    return imguiGuardedCall(&sehPanel, &c);
}

void crashed(ui::PanelOwner* o, const char* where) { pluginCrashed(plugin(o), where); }
int gameState() { return static_cast<int>(game().gameState()); }
void log(int level, const char* ownerId, const char* text) { logLine(level, ownerId, "%s", text); }
void setString(const std::string& k, const std::string& v) { hostSetSetting(k, v); }
void setInt(const std::string& k, int v) { hostSetSettingInt(k, v); }

} // namespace

void panelsInit() {
    ui::PanelHost h;
    h.ownerInfo = &ownerInfo;
    h.ownerState = &ownerState;
    h.style = &hostStyle;
    h.gameState = &gameState;
    h.layoutMode = &layoutModeOn;
    h.setLayoutMode = &setLayoutMode;
    h.hostFlags = &hostFlagsAll;
    h.getString = &hostSetting;
    h.setString = &setString;
    h.getInt = &hostSettingInt;
    h.setInt = &setInt;
    h.log = &log;
    h.callDraw = &callDraw;
    h.crashed = &crashed;
    ui::setPanelHost(h);
}

HorizonResult panelRegister(Plugin* p, const HorizonPanelDef* def) { return ui::panelRegister(owner(p), def); }
void panelUnregister(Plugin* p, const char* key) { ui::panelUnregister(owner(p), key); }
void panelsRemovePlugin(Plugin* p) { ui::panelsRemoveOwner(owner(p)); }
int32_t panelVisible(Plugin* p, const char* key) { return ui::panelVisible(owner(p), key); }
void panelsSuspend(Plugin* by, const std::string& pluginId, const std::string& keyPrefix, bool on) {
    ui::panelsSuspend(owner(by), pluginId, keyPrefix, on);
}

uint32_t hostFlagsAll() {
    uint32_t f = 0;
    for (auto& up : plugins())
        if (up->running) f |= up->hostFlags;
    return f;
}

} // namespace horizon

// Test program only (tests\host_test.cpp): where a panel's window is. out[0..5]: x, y, width, height of its window
// in the last frame, then the place it keeps (x, y; -1 not placed). Returns 1 when it was drawn in the last
// frame, 0 when not, -1 unknown panel or in a game.
extern "C" __declspec(dllexport) int __cdecl HorizonHost_TestPanel(const char* pluginId, const char* key, float* out) {
    using namespace horizon;
    if (state().loader != LoaderKind::Test || !pluginId || !key) return -1;
    return ui::panelTestInfo(pluginId, key, out);
}

// Test program only: suspend_widgets as plugin byId would call it (without the API's own-id check, so the single
// test module can hide its own widget). Returns 0, -1 unknown plugin or in a game.
extern "C" __declspec(dllexport) int __cdecl HorizonHost_TestSuspend(const char* byId, const char* pluginId, const char* prefix, int on) {
    using namespace horizon;
    if (state().loader != LoaderKind::Test || !byId || !pluginId) return -1;
    Plugin* by = findPlugin(byId);
    if (!by) return -1;
    panelsSuspend(by, pluginId, prefix ? prefix : "", on != 0);
    return 0;
}

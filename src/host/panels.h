// Panels (ABI minor 2): the code is in horizon-ui-core (ui-core/src/panels.cpp). This is Horizon's side: the calls
// with its Plugin objects, the host flags of every plugin and the hooks (panels_glue.cpp).
#pragma once

#include <string>
#include <vector>

#include "horizon_plugin.h"
#include "horizon_ui/panels.h"

namespace horizon {

struct Plugin;

// Connects horizon-ui-core's panels to this host (settings, log, game state, guarded draw calls). Once, at start.
void panelsInit();

HorizonResult panelRegister(Plugin* p, const HorizonPanelDef* def);
void panelUnregister(Plugin* p, const char* key);
void panelsRemovePlugin(Plugin* p);
int32_t panelVisible(Plugin* p, const char* key);
void panelsSuspend(Plugin* by, const std::string& pluginId, const std::string& keyPrefix, bool on);
uint32_t hostFlagsAll(); // OR of every running plugin's set_host_flag bits

using ui::PanelsFrame;
using ui::panelDrawTab;
using ui::panelsBeginFrame;
using ui::panelsDrawLayout;
using ui::panelsDrawVideo;
using ui::panelsDrawWindows;
using ui::panelSetWidgetShown;
using ui::panelsResetLayout;
using ui::panelsSaveAll;
using ui::panelsWantFrame;
using ui::panelTabLabel;
using ui::panelViews;

} // namespace horizon

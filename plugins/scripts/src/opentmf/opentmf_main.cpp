// Horizon Scripts as an OpenTMF plugin: turns on horizon_on_opentmf.h for plugin_main.cpp's exports (the page is two
// panels, so no DrawMenu). Built by sdk/opentmf/plugins/CMakeLists.txt with HZ_OPENTMF, never by build_plugin.cmd.
#include "imgui.h"
#define HZOT_DRAW_OVERLAY
#define HZOT_ON_EVENT
#define HZOT_SET_ENABLED
#define HORIZON_ON_OPENTMF_IMPLEMENTATION
#include "horizon_on_opentmf.h"

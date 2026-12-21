// TMX Browser as an OpenTMF plugin: turns on horizon_on_opentmf.h for tmx_browser.cpp's exports. Built by
// sdk/opentmf/plugins/CMakeLists.txt (tmx_net.cpp with HZ_OPENTMF: the host's http_request_sync), never by
// build_plugin.cmd. Extra capability: network.
#include "imgui.h"
#define HZOT_DRAW_OVERLAY
#define HZOT_SET_ENABLED
#define HZOT_EXTRA_CAPS OTMF_CAP_NETWORK
#define HORIZON_ON_OPENTMF_IMPLEMENTATION
#include "horizon_on_opentmf.h"

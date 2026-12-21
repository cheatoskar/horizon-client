// TMX Upload as an OpenTMF plugin: turns on horizon_on_opentmf.h for tmx_upload.cpp's exports. Built by
// sdk/opentmf/plugins/CMakeLists.txt with HZ_OPENTMF (no sockets, no TM Horizon switch), never by build_plugin.cmd.
// Extra capability: game control, for save_replay ("Upload last" asks the host to save the replay of a finish).
#include "imgui.h"
#define HZOT_DRAW_MENU
#define HZOT_DRAW_OVERLAY
#define HZOT_ON_EVENT
#define HZOT_SET_ENABLED
#define HZOT_EXTRA_CAPS OTMF_CAP_GAME_CONTROL
#define HORIZON_ON_OPENTMF_IMPLEMENTATION
#include "horizon_on_opentmf.h"

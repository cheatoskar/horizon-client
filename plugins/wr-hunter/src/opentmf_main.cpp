// WR Hunter as an OpenTMF plugin: turns on horizon_on_opentmf.h for wr_hunter.cpp's exports. Built by
// sdk/opentmf/plugins/CMakeLists.txt with game_opentmf.cpp and tmx_direct.cpp, never by build_plugin.cmd.
// Extra capabilities: network (TMX through http_request), game control (Race the record, ghosts: play_map_file).
#include "imgui.h"
#define HZOT_DRAW_MENU
#define HZOT_DRAW_OVERLAY
#define HZOT_ON_EVENT
#define HZOT_SET_ENABLED
#define HZOT_EXTRA_CAPS (OTMF_CAP_NETWORK | OTMF_CAP_GAME_CONTROL)
#define HORIZON_ON_OPENTMF_IMPLEMENTATION
#include "horizon_on_opentmf.h"

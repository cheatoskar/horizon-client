// Input Display as an OpenTMF plugin: turns on horizon_on_opentmf.h for input_display.cpp's exports. Built by
// sdk/opentmf/plugins/CMakeLists.txt together with source_opentmf.cpp, never by build_plugin.cmd.
#include "imgui.h"
#define HZOT_DRAW_MENU
#define HZOT_DRAW_OVERLAY
#define HZOT_SET_ENABLED
// On OpenTMF "read-game" is only granted together with OTMF_CAP_GAME_EVENTS; Horizon reads the game's memory and has
// no such bit, so without this get_car_state answers OTMF_ERR_PERMISSION and the widget stays empty.
#define HZOT_EXTRA_CAPS OTMF_CAP_GAME_EVENTS
#define HORIZON_ON_OPENTMF_IMPLEMENTATION
#include "horizon_on_opentmf.h"

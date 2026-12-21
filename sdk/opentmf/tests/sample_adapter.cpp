// plugins/sample/sample.cpp, unchanged, as an OpenTMF plugin: this file only turns on the adapter for it.
#include "imgui.h"
#define HZOT_DRAW_MENU
#define HZOT_DRAW_OVERLAY
#define HZOT_ON_EVENT
#define HZOT_SET_ENABLED
#define HORIZON_ON_OPENTMF_IMPLEMENTATION
#include "horizon_on_opentmf.h"

extern "C" const char* hzot_test_last() { return ""; }
extern "C" int32_t hzot_test_hook(const char*, char*, int32_t) { return -1; }

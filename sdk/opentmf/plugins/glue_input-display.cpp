// Test glue for otmf_input-display_test: the plugin's own test hook.
#include <stdint.h>

extern "C" int32_t HorizonClient_TestHook(const char* cmd, char* out, int32_t outSize);
extern "C" const char* hzot_test_last() { return ""; }
extern "C" int32_t hzot_test_hook(const char* cmd, char* out, int32_t outSize) { return HorizonClient_TestHook(cmd, out, outSize); }

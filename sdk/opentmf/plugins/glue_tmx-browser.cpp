// Test glue for otmf_tmx-browser_test: the plugin's own test hook. Its requests go through the fake host's
// http_request_sync (fake_tmx.h answers), not through the plugin's test fetcher.
#include <stdint.h>

extern "C" int32_t HorizonClient_TestHook(const char* cmd, char* out, int32_t outSize);
extern "C" const char* hzot_test_last() { return ""; }
extern "C" int32_t hzot_test_hook(const char* cmd, char* out, int32_t outSize) { return HorizonClient_TestHook(cmd, out, outSize); }

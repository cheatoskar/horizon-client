// Test glue for otmf_scripts_test: Horizon Scripts has no test hook; the fake host checks its log.
#include <stdint.h>

extern "C" const char* hzot_test_last() { return ""; }
extern "C" int32_t hzot_test_hook(const char*, char*, int32_t) { return -1; }

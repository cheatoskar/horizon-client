// Test glue for otmf_tmx-upload_test: the plugin's test hook and the request hook, behind one string command.
//   "op <n> <arg>"                     HorizonPlugin_TestHook
//   "req <METHOD> <target> <key> <body>"   one request through the bridge's handler (what a server would pass on);
//                                      answer "<status> <body>"; key and body "-" = none
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

extern "C" int32_t HorizonPlugin_TestHook(int32_t op, int32_t arg, char* out, int32_t outSize);
extern "C" int32_t HorizonPlugin_TestRequest(const char* method, const char* target, const char* key, const char* body, char* out, int32_t outSize);

extern "C" const char* hzot_test_last() { return ""; }

extern "C" int32_t hzot_test_hook(const char* cmd, char* out, int32_t outSize) {
    if (out && outSize > 0) out[0] = 0;
    if (!cmd) return -1;
    if (strncmp(cmd, "op ", 3) == 0) {
        const int op = atoi(cmd + 3);
        const char* sp = strchr(cmd + 3, ' ');
        return HorizonPlugin_TestHook(op, sp ? atoi(sp + 1) : 0, out, outSize);
    }
    if (strncmp(cmd, "req ", 4) == 0) {
        std::string rest = cmd + 4, parts[4];
        for (int i = 0; i < 3; i++) { // method, target, key; the rest is the body
            const size_t sp = rest.find(' ');
            parts[i] = rest.substr(0, sp);
            rest = sp == std::string::npos ? std::string() : rest.substr(sp + 1);
        }
        parts[3] = rest;
        char body[2048] = "";
        const int status = HorizonPlugin_TestRequest(parts[0].c_str(), parts[1].c_str(), parts[2] == "-" ? "" : parts[2].c_str(),
                                                     parts[3] == "-" ? "" : parts[3].c_str(), body, sizeof(body));
        if (out && outSize > 0) snprintf(out, static_cast<size_t>(outSize), "%d %s", status, body);
        return 0;
    }
    return -1;
}

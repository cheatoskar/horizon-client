// Native calls from a script into C++ on this platform (the part of AngelScript that needs the asm files):
// ints, a 64-bit int, doubles and floats mixed, a string in and a string returned by value, a method on an object.
// Built by plugins/scripts/CMakeLists.txt for Windows x64, Linux x86_64 and Android arm64. Exit 0 = every call
// arrived with the right values; it also fails when AngelScript was built with AS_MAX_PORTABILITY (no native calls).
#include <angelscript.h>
#include <scriptstdstring/scriptstdstring.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace {

int add3(int a, int b, int c) { return a + b + c; }
double mix(double a, float b, int c) { return a + static_cast<double>(b) * c; }
asINT64 big(asINT64 a, asINT64 b) { return a + b; }
float scale(float a, float b) { return a * b; }
std::string greet(const std::string& name) { return "hi " + name; }

struct Counter {
    int value = 0;
    int bump(int by) { return value += by; }
};
Counter g_counter;
Counter* counter() { return &g_counter; }

void onMessage(const asSMessageInfo* msg, void*) {
    std::printf("%s (%d, %d): %s\n", msg->section, msg->row, msg->col, msg->message);
}

const char* kScript = R"(
int run() {
    int a = add3(1, 2, 3);
    double m = mix(1.5, 2.25f, 4);
    int64 b = big(5000000000, 7);
    string g = greet("OpenTMF");
    Counter@ c = counter();
    int k = c.bump(5);
    k = c.bump(5);
    float s = scale(3.0f, 0.5f);
    if (a != 6) return 1;
    if (m != 10.5) return 2;
    if (b != 5000000007) return 3;
    if (g != "hi OpenTMF") return 4;
    if (k != 10) return 5;
    if (s != 1.5f) return 6;
    return 0;
}
)";

} // namespace

int main() {
    std::printf("AngelScript %s, options: %s\n", asGetLibraryVersion(), asGetLibraryOptions());
    if (std::strstr(asGetLibraryOptions(), "AS_MAX_PORTABILITY")) {
        std::printf("FAIL: built without native calling conventions\n");
        return 10;
    }
    asIScriptEngine* e = asCreateScriptEngine();
    if (!e) return 11;
    e->SetMessageCallback(asFUNCTION(onMessage), nullptr, asCALL_CDECL);
    RegisterStdString(e);
    int r = 0;
    r |= e->RegisterGlobalFunction("int add3(int, int, int)", asFUNCTION(add3), asCALL_CDECL) < 0;
    r |= e->RegisterGlobalFunction("double mix(double, float, int)", asFUNCTION(mix), asCALL_CDECL) < 0;
    r |= e->RegisterGlobalFunction("int64 big(int64, int64)", asFUNCTION(big), asCALL_CDECL) < 0;
    r |= e->RegisterGlobalFunction("float scale(float, float)", asFUNCTION(scale), asCALL_CDECL) < 0;
    r |= e->RegisterGlobalFunction("string greet(const string &in)", asFUNCTION(greet), asCALL_CDECL) < 0;
    r |= e->RegisterObjectType("Counter", 0, asOBJ_REF | asOBJ_NOCOUNT) < 0;
    r |= e->RegisterObjectMethod("Counter", "int bump(int)", asMETHOD(Counter, bump), asCALL_THISCALL) < 0;
    r |= e->RegisterGlobalFunction("Counter@ counter()", asFUNCTION(counter), asCALL_CDECL) < 0;
    if (r) {
        std::printf("FAIL: registering\n");
        return 12;
    }
    asIScriptModule* mod = e->GetModule("smoke", asGM_ALWAYS_CREATE);
    if (mod->AddScriptSection("smoke", kScript) < 0 || mod->Build() < 0) {
        std::printf("FAIL: build\n");
        return 13;
    }
    asIScriptContext* ctx = e->CreateContext();
    ctx->Prepare(mod->GetFunctionByDecl("int run()"));
    const int ex = ctx->Execute();
    const int result = ex == asEXECUTION_FINISHED ? static_cast<int>(ctx->GetReturnDWord()) : -1;
    ctx->Release();
    e->ShutDownAndRelease();
    if (result != 0) {
        std::printf("FAIL: check %d (execute %d)\n", result, ex);
        return 20 + (result < 0 ? 0 : result);
    }
    std::printf("PASS: native calls\n");
    return 0;
}

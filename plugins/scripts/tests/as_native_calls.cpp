// Native calls from a script into C++ on this platform (the part of AngelScript that needs the asm files):
// ints, a 64-bit int, doubles and floats mixed, a string in and a string returned by value, a method on an object, small
// types (bool, int8, uint16) whose script stack slot has other bits above the value.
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

// Small types with a dirty upper half, as the calling conventions allow for a returned bool (only AL counts): registered
// as "bool dirtyTrue()" and so on, the script engine copies the whole 32 bits into the argument slot of the next call.
// clang on x86-64 reads the full register in the called function; the lengths below came out as billions (string + bool
// crashed at engine start of the scripts plugin).
unsigned dirtyTrue() { return 0x88026A01u; }
unsigned dirtyFalse() { return 0x88026A00u; }
unsigned dirtyMinus2() { return 0x123456FEu; }
unsigned dirtyWord() { return 0xABCD8001u; }
unsigned boolLength(bool b) { return b ? 4u : 5u; }
int fromInt8(signed char v) { return v; }
int fromInt16(short v) { return v; }
unsigned fromUInt8(unsigned char v) { return v; }
unsigned fromUInt16(unsigned short v) { return v; }
unsigned eighth(int, int, int, int, int, int, int, bool b, int, bool c) { return (b ? 4u : 5u) * 10u + (c ? 4u : 5u); }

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
    if (boolLength(dirtyTrue()) != 4) return 7;
    if (boolLength(dirtyFalse()) != 5) return 8;
    if (fromInt8(dirtyMinus2()) != -2) return 9;
    if (fromUInt8(dirtyByte()) != 254) return 10;
    if (fromInt16(dirtyShort()) != -32767) return 11;
    if (fromUInt16(dirtyWord()) != 32769) return 12;
    if (eighth(1, 2, 3, 4, 5, 6, 7, dirtyTrue(), 9, dirtyFalse()) != 45) return 13;
    if ("on: " + dirtyTrue() + dirtyFalse() != "on: truefalse") return 14;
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
    r |= e->RegisterGlobalFunction("bool dirtyTrue()", asFUNCTION(dirtyTrue), asCALL_CDECL) < 0;
    r |= e->RegisterGlobalFunction("bool dirtyFalse()", asFUNCTION(dirtyFalse), asCALL_CDECL) < 0;
    r |= e->RegisterGlobalFunction("int8 dirtyMinus2()", asFUNCTION(dirtyMinus2), asCALL_CDECL) < 0;
    r |= e->RegisterGlobalFunction("uint8 dirtyByte()", asFUNCTION(dirtyMinus2), asCALL_CDECL) < 0;
    r |= e->RegisterGlobalFunction("int16 dirtyShort()", asFUNCTION(dirtyWord), asCALL_CDECL) < 0;
    r |= e->RegisterGlobalFunction("uint16 dirtyWord()", asFUNCTION(dirtyWord), asCALL_CDECL) < 0;
    r |= e->RegisterGlobalFunction("uint boolLength(bool)", asFUNCTION(boolLength), asCALL_CDECL) < 0;
    r |= e->RegisterGlobalFunction("int fromInt8(int8)", asFUNCTION(fromInt8), asCALL_CDECL) < 0;
    r |= e->RegisterGlobalFunction("uint fromUInt8(uint8)", asFUNCTION(fromUInt8), asCALL_CDECL) < 0;
    r |= e->RegisterGlobalFunction("int fromInt16(int16)", asFUNCTION(fromInt16), asCALL_CDECL) < 0;
    r |= e->RegisterGlobalFunction("uint fromUInt16(uint16)", asFUNCTION(fromUInt16), asCALL_CDECL) < 0;
    r |= e->RegisterGlobalFunction("uint eighth(int, int, int, int, int, int, int, bool, int, bool)", asFUNCTION(eighth), asCALL_CDECL) < 0;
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

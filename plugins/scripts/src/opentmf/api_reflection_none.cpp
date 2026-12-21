// Reflection namespace and the Nod type on OpenTMF: the same declarations as api_reflection.cpp, so a script written for
// Horizon Client compiles unchanged, but OpenTMF has no engine objects to read (PLUGIN-API.md 7). Every call returns
// its "nothing" value (0, "", null Nod, -1 for counts) and Reflection::LastError() says why. Scripts check
// Reflection::Available() (false here) or use the typed Game::CurrentRace() instead.
#include <stdint.h>

#include <new>
#include <string>

#include "angelscript.h"
#include "api_types.h"
#include "engine.h"

namespace hs {
namespace {

struct Nod {
    uint32_t ptr; // always 0 here; same size as on Horizon Client
};

const char* const kNone = "not available in OpenTMF";

bool needRead(const char* what) { return requirePerm(PermReadGame, what); }

int absInt(const std::string&) { return needRead("Reflection::GetInt"), 0; }
uint32_t absUint(const std::string&) { return needRead("Reflection::GetUint"), 0u; }
float absFloat(const std::string&) { return needRead("Reflection::GetFloat"), 0.0f; }
bool absBool(const std::string&) { return needRead("Reflection::GetBool"), false; }
std::string absString(const std::string&) { return needRead("Reflection::GetString"), std::string(); }
Vec3 absVec3(const std::string&) { return needRead("Reflection::GetVec3"), Vec3{0, 0, 0}; }
Nod absNod(const std::string&) { return needRead("Reflection::GetNod"), Nod{0}; }
int absCount(const std::string&) { return needRead("Reflection::GetCount"), -1; }
Nod root(const std::string&) { return needRead("Reflection::Root"), Nod{0}; }

int nodInt(const std::string&, const Nod*) { return needRead("Nod::GetInt"), 0; }
uint32_t nodUint(const std::string&, const Nod*) { return needRead("Nod::GetUint"), 0u; }
float nodFloat(const std::string&, const Nod*) { return needRead("Nod::GetFloat"), 0.0f; }
bool nodBool(const std::string&, const Nod*) { return needRead("Nod::GetBool"), false; }
std::string nodString(const std::string&, const Nod*) { return needRead("Nod::GetString"), std::string(); }
Vec3 nodVec3(const std::string&, const Nod*) { return needRead("Nod::GetVec3"), Vec3{0, 0, 0}; }
Nod nodNod(const std::string&, const Nod*) { return needRead("Nod::GetNod"), Nod{0}; }
int nodCount(const std::string&, const Nod*) { return needRead("Nod::GetCount"), -1; }

bool nodIsNull(const Nod* s) { return s->ptr == 0; }
std::string nodClassName(const Nod*) { return std::string(); }
bool nodIsKindOf(const std::string&, const Nod*) { return false; }
bool nodEquals(const Nod& o, const Nod* s) { return o.ptr == s->ptr; }
void nodDefault(Nod* self) { new (self) Nod{0}; }

bool available() { return needRead("Reflection::Available"), false; }
std::string lastError() { return kNone; }

} // namespace

void reflectionBeginFrame(int) {}
void reflectionShutdown() {}

#define R(x)                                                                                                                                         \
    do {                                                                                                                                             \
        if ((x) < 0) return false;                                                                                                                   \
    } while (0)

bool registerReflectionApi(asIScriptEngine* e) {
    R(e->RegisterObjectType("Nod", sizeof(Nod), asOBJ_VALUE | asOBJ_POD | asOBJ_APP_CLASS_ALLINTS | asGetTypeTraits<Nod>()));
    R(e->RegisterObjectBehaviour("Nod", asBEHAVE_CONSTRUCT, "void f()", asFUNCTION(nodDefault), asCALL_CDECL_OBJLAST));
    R(e->RegisterObjectMethod("Nod", "bool IsNull() const", asFUNCTION(nodIsNull), asCALL_CDECL_OBJLAST));
    R(e->RegisterObjectMethod("Nod", "string ClassName() const", asFUNCTION(nodClassName), asCALL_CDECL_OBJLAST));
    R(e->RegisterObjectMethod("Nod", "bool IsKindOf(const string &in className) const", asFUNCTION(nodIsKindOf), asCALL_CDECL_OBJLAST));
    R(e->RegisterObjectMethod("Nod", "bool opEquals(const Nod &in) const", asFUNCTION(nodEquals), asCALL_CDECL_OBJLAST));
    R(e->RegisterObjectMethod("Nod", "Nod GetNod(const string &in path) const", asFUNCTION(nodNod), asCALL_CDECL_OBJLAST));
    R(e->RegisterObjectMethod("Nod", "int GetInt(const string &in path) const", asFUNCTION(nodInt), asCALL_CDECL_OBJLAST));
    R(e->RegisterObjectMethod("Nod", "uint GetUint(const string &in path) const", asFUNCTION(nodUint), asCALL_CDECL_OBJLAST));
    R(e->RegisterObjectMethod("Nod", "float GetFloat(const string &in path) const", asFUNCTION(nodFloat), asCALL_CDECL_OBJLAST));
    R(e->RegisterObjectMethod("Nod", "bool GetBool(const string &in path) const", asFUNCTION(nodBool), asCALL_CDECL_OBJLAST));
    R(e->RegisterObjectMethod("Nod", "string GetString(const string &in path) const", asFUNCTION(nodString), asCALL_CDECL_OBJLAST));
    R(e->RegisterObjectMethod("Nod", "vec3 GetVec3(const string &in path) const", asFUNCTION(nodVec3), asCALL_CDECL_OBJLAST));
    R(e->RegisterObjectMethod("Nod", "int GetCount(const string &in path) const", asFUNCTION(nodCount), asCALL_CDECL_OBJLAST));

    R(e->SetDefaultNamespace("Reflection"));
    R(e->RegisterGlobalFunction("bool Available()", asFUNCTION(available), asCALL_CDECL));
    R(e->RegisterGlobalFunction("string LastError()", asFUNCTION(lastError), asCALL_CDECL));
    R(e->RegisterGlobalFunction("Nod Root(const string &in name)", asFUNCTION(root), asCALL_CDECL));
    R(e->RegisterGlobalFunction("Nod GetNod(const string &in path)", asFUNCTION(absNod), asCALL_CDECL));
    R(e->RegisterGlobalFunction("int GetInt(const string &in path)", asFUNCTION(absInt), asCALL_CDECL));
    R(e->RegisterGlobalFunction("uint GetUint(const string &in path)", asFUNCTION(absUint), asCALL_CDECL));
    R(e->RegisterGlobalFunction("float GetFloat(const string &in path)", asFUNCTION(absFloat), asCALL_CDECL));
    R(e->RegisterGlobalFunction("bool GetBool(const string &in path)", asFUNCTION(absBool), asCALL_CDECL));
    R(e->RegisterGlobalFunction("string GetString(const string &in path)", asFUNCTION(absString), asCALL_CDECL));
    R(e->RegisterGlobalFunction("vec3 GetVec3(const string &in path)", asFUNCTION(absVec3), asCALL_CDECL));
    R(e->RegisterGlobalFunction("int GetCount(const string &in path)", asFUNCTION(absCount), asCALL_CDECL));
    R(e->SetDefaultNamespace(""));
    return true;
}

} // namespace hs

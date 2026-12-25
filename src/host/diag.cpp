// What a report needs when a game runs out of memory: black areas come without a crash, so they have to be readable
// from the log alone.
//  - once a minute: address space, largest free block, graphics memory
//  - ESWC, Sunrise, Original: every texture or buffer the graphics driver refused, with size, format and memory
//  - an access violation outside Horizon's own code, with its place in the exe; the game's own handler goes on
// Log only. Nothing is changed, every call goes through as the game made it.
#include <d3d9.h>

#include <cstdio>
#include <cwchar>

#include "host/crashnote.h"
#include "host/host.h"

namespace horizon {
namespace {

constexpr int kCreateTexture = 23, kCreateCube = 25, kCreateVertices = 26, kCreateIndices = 27;
using TextureFn = HRESULT(APIENTRY*)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);
using CubeFn = HRESULT(APIENTRY*)(IDirect3DDevice9*, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DCubeTexture9**, HANDLE*);
using VerticesFn = HRESULT(APIENTRY*)(IDirect3DDevice9*, UINT, DWORD, DWORD, D3DPOOL, IDirect3DVertexBuffer9**, HANDLE*);
using IndicesFn = HRESULT(APIENTRY*)(IDirect3DDevice9*, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DIndexBuffer9**, HANDLE*);
TextureFn g_texture = nullptr;
CubeFn g_cube = nullptr;
VerticesFn g_vertices = nullptr;
IndicesFn g_indices = nullptr;

void** g_table = nullptr;  // one device table: the game's
bool g_oldGame = false;
volatile LONG g_refused = 0, g_faults = 0;
volatile LONG g_graphicsMb = -1;

void refused(const char* what, HRESULT hr, UINT w, UINT h, UINT levels, DWORD usage, DWORD format, D3DPOOL pool) {
    const LONG n = InterlockedIncrement(&g_refused);
    if (n > 20) return;
    char mem[96];
    describeMemory(mem, sizeof(mem));
    HWARN("d3d: %s refused: 0x%08lx%s, %ux%u levels %u usage 0x%lx format %lu pool %d; memory: %s, graphics %ld MB free%s", what,
          static_cast<unsigned long>(hr), hr == D3DERR_OUTOFVIDEOMEMORY || hr == E_OUTOFMEMORY ? " (out of memory)" : "", w, h, levels, usage,
          format, static_cast<int>(pool), mem, g_graphicsMb, n == 20 ? " (last line of this kind)" : "");
}

HRESULT APIENTRY textureDetour(IDirect3DDevice9* d, UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT f, D3DPOOL pool, IDirect3DTexture9** out, HANDLE* shared) {
    const HRESULT hr = g_texture(d, w, h, levels, usage, f, pool, out, shared);
    if (FAILED(hr)) refused("texture", hr, w, h, levels, usage, f, pool);
    return hr;
}
HRESULT APIENTRY cubeDetour(IDirect3DDevice9* d, UINT edge, UINT levels, DWORD usage, D3DFORMAT f, D3DPOOL pool, IDirect3DCubeTexture9** out, HANDLE* shared) {
    const HRESULT hr = g_cube(d, edge, levels, usage, f, pool, out, shared);
    if (FAILED(hr)) refused("cube texture", hr, edge, edge, levels, usage, f, pool);
    return hr;
}
HRESULT APIENTRY verticesDetour(IDirect3DDevice9* d, UINT length, DWORD usage, DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer9** out, HANDLE* shared) {
    const HRESULT hr = g_vertices(d, length, usage, fvf, pool, out, shared);
    if (FAILED(hr)) refused("vertex buffer (bytes)", hr, length, 1, 1, usage, fvf, pool);
    return hr;
}
HRESULT APIENTRY indicesDetour(IDirect3DDevice9* d, UINT length, DWORD usage, D3DFORMAT f, D3DPOOL pool, IDirect3DIndexBuffer9** out, HANDLE* shared) {
    const HRESULT hr = g_indices(d, length, usage, f, pool, out, shared);
    if (FAILED(hr)) refused("index buffer (bytes)", hr, length, 1, 1, usage, f, pool);
    return hr;
}

template <typename Fn> void put(void** table, int slot, Fn* next, Fn detour) {
    void* now = nullptr;
    if (!readPointer(&table[slot], &now) || !now || now == reinterpret_cast<void*>(detour)) return;
    *next = reinterpret_cast<Fn>(now);
    writePointer(&table[slot], reinterpret_cast<void*>(detour));
}

// Horizon and its plugins probe memory on purpose and catch it themselves: only faults elsewhere are news.
bool ownCode(const void* address) {
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(address), &m)) return false;
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&diagInstall), &self);
    if (m == self) return true;
    wchar_t file[MAX_PATH] = L"";
    GetModuleFileNameW(m, file, MAX_PATH);
    _wcslwr_s(file);
    return wcsstr(file, L"\\plugins\\") != nullptr;
}

LONG CALLBACK onException(EXCEPTION_POINTERS* ep) {
    const EXCEPTION_RECORD* r = ep->ExceptionRecord;
    if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || g_faults >= 8) return EXCEPTION_CONTINUE_SEARCH;
    static thread_local bool inside = false;
    static void* volatile seen[8];
    if (inside || ownCode(r->ExceptionAddress)) return EXCEPTION_CONTINUE_SEARCH;
    for (void* s : seen)
        if (s == r->ExceptionAddress) return EXCEPTION_CONTINUE_SEARCH;
    const LONG n = InterlockedIncrement(&g_faults);
    if (n > 8) return EXCEPTION_CONTINUE_SEARCH;
    seen[n - 1] = r->ExceptionAddress;
    inside = true;
    try {
        char where[160], mem[96];
        describeAddress(r->ExceptionAddress, where, sizeof(where));
        describeMemory(mem, sizeof(mem));
        const bool more = r->NumberParameters >= 2;
        HWARN("fault in the game: access violation at %s (%p), %s %p, thread %lu; memory: %s, graphics %ld MB free. The game may go on", where,
              r->ExceptionAddress, more && r->ExceptionInformation[0] == 1 ? "writing" : more && r->ExceptionInformation[0] == 8 ? "running" : "reading",
              reinterpret_cast<void*>(more ? r->ExceptionInformation[1] : 0), GetCurrentThreadId(), mem, g_graphicsMb);
    } catch (...) { // no memory left for the log's copy: the line itself is written before that
    }
    inside = false;
    return EXCEPTION_CONTINUE_SEARCH;
}

DWORD WINAPI minutes(void*) {
    for (DWORD wait = 20000;; wait = 60000) {
        Sleep(wait);
        try {
            char mem[96];
            describeMemory(mem, sizeof(mem)); // walks the address space: not on the game's thread
            HLOG("memory: %s, graphics %ld MB free, %ld refused by the driver", mem, g_graphicsMb, g_refused);
        } catch (...) {
        }
    }
}

} // namespace

void diagInstall(bool oldGame) {
    g_oldGame = oldGame;
    AddVectoredExceptionHandler(0, &onException);
    if (HANDLE t = CreateThread(nullptr, 64 * 1024, &minutes, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr)) CloseHandle(t);
}

void diagDevice(IDirect3DDevice9* dev) {
    void** table = nullptr;
    if (!g_oldGame || g_table || !readPointer(dev, reinterpret_cast<void**>(&table)) || !table) return;
    g_table = table;
    put<TextureFn>(table, kCreateTexture, &g_texture, &textureDetour);
    put<CubeFn>(table, kCreateCube, &g_cube, &cubeDetour);
    put<VerticesFn>(table, kCreateVertices, &g_vertices, &verticesDetour);
    put<IndicesFn>(table, kCreateIndices, &g_indices, &indicesDetour);
    HLOG("d3d: textures and buffers the driver refuses are logged");
}

void diagFrame(IDirect3DDevice9* dev) {
    static DWORD last = 0;
    const DWORD now = GetTickCount();
    if (last && now - last < 30000) return;
    last = now ? now : 1;
    InterlockedExchange(&g_graphicsMb, static_cast<LONG>(dev->GetAvailableTextureMem() / (1024 * 1024)));
}

} // namespace horizon

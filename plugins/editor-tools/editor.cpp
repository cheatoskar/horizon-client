// How the game itself does it (CTrackManiaEditorFree::TreatInput 0x477a50, a click with a block and with the eraser):
//   place:  CanPlaceBlock, PlaceBlockSimple (= PlaceBlock with the chosen block) at the cursor, CTrackMania::AutoSave
//   remove: GetBlockFromPlayField, RemoveBlock, AutoSave
//   roads:  each cell is placed alone (shape 0), then AutoLinkRoads joins it with the one drawn before (PlaceRoadBlocks)
//   both:   PlayfieldModified, then CGameCtnApp::UpdateBlockMobils and UpdateIconsStyle
// AutoSave stores the whole map as one undo step, so many blocks followed by one AutoSave are one step.
// UpdateBlockMobils moves new blocks from the map's waiting list into the scene: without it they exist unseen.
#include "editor.h"

#include <stdio.h>
#include <string.h>
#include <windows.h>

namespace editor {
namespace {

constexpr uintptr_t kLinkBase = 0x400000;

// Where things are in the game's objects. The older games were built by another compiler: other places, and undo is one
// function of the app instead of two buttons of the editor. Everything else works the same way in all five games.
struct Layout {
    bool old;
    // vtable slots, in bytes
    size_t modified;    // editor: PlayfieldModified()
    size_t canPlace;    // editor: CanPlaceBlock(info, GmNat3, dir, CFastStringInt&)
    size_t place;       // editor: PlaceBlock(info, skin, GmNat3, dir, variant, flag)
    size_t remove;      // editor: RemoveBlock(block, 1)
    size_t linkRoads;   // editor: AutoLinkRoads(GmNat3, GmNat3)
    size_t updateCursor; // editor: UpdateCursor(1), the cursor takes on the chosen block
    size_t showBlocks;  // app: UpdateBlockMobils()
    size_t treeUpdate;  // the frame's tree, called with 0 after UpdateBox
    size_t mobilShow, mobilHide; // the frame's mobil
    // members
    size_t appEditor;
    size_t editorChallenge, editorCursor;
    size_t editorFrame, editorFrameMobil; // CGameOutlineBox, colour at +0x30
    size_t editorBlocked;   // Forever: not 0: ButtonUndoOnClick only shows a hint. Old: the mode, undo works in 4 and 5
    size_t challengeBlocks; // {count, blocks}
    size_t challengeCollection, challengeBlockInfo, challengeSize;
    size_t collectionArticles; // {count, articles}
    size_t infoType;
    size_t blockCoord, blockDir;
    size_t blockFlags;      // 0..5 variant, 12 on the ground, 13 the flag, 14 pillar
    size_t mobilItem, itemTree, treeRoot; // CSceneMobil::GetTree
    size_t pick[4];         // editor: the way to what the mouse points at, followed every frame
    size_t pickValid, pickPoint; // there: not 0 with something under the mouse; the point in the world
    size_t inFrame;         // renderer: 1 while it draws a frame, until after Present
    // models (CPlugTree)
    size_t treeCount, treeChild, treeAdd, treeDelete; // slots: GetNbChild(), GetChild(i), AddChild(tree), DeleteChild(i)
    size_t treeLocation, treeFlags;  // GmIso4; its use is kUsesLocation
    size_t infoGroundSize, infoAirSize; // GmNat3 of the block's two versions
};
constexpr Layout kForever = {false, 0xb4, 0xe8, 0x10c, 0x114, 0x124, 0xd4, 0x98, 0xbc, 0x100, 0x104, 0x414, 0x20, 0xbc, 0x3fc, 0x400, 0x47c,
                             0x54, 0x90, 0x94, 0xa8, 0x50, 0x7c, 0x48, 0x54, 0x60, 0x28, 0x14, 0x64, {0x18, 0x74, 0x30, 0x1a0}, 0xd4, 0x68, 0x348,
                             0x7c, 0x80, 0x88, 0x9c, 0x5c, 0x9c, 0x58, 0x64};
constexpr Layout kEswc = {true, 0xc0, 0xf0, 0x114, 0x11c, 0x12c, 0xdc, 0x12c, 0xcc, 0x110, 0x114, 0x2e4, 0x18, 0xb4, 0x3f4, 0x3f8, 0x30,
                          0x74, 0xb0, 0xb4, 0xc8, 0x48, 0x78, 0x38, 0x44, 0x4c, 0x3c, 0x50, 0x64, {0x14, 0x138, 0x40, 0x1b8}, 0xbc, 0x54, 0x2f8,
                          0x8c, 0x90, 0x98, 0xac, 0x5c, 0x9c, 0x54, 0x60};
constexpr Layout kSunrise = {true, 0xc0, 0xf0, 0x114, 0x11c, 0x12c, 0xdc, 0x118, 0xcc, 0x110, 0x114, 0x29c, 0x18, 0xb4, 0x3f4, 0x3f8, 0x30,
                             0x74, 0xb4, 0xb8, 0xcc, 0x48, 0x74, 0x38, 0x44, 0x4c, 0x3c, 0x54, 0x68, {0x14, 0x124, 0x40, 0x1b8}, 0xbc, 0x54, 0x318,
                             0x8c, 0x90, 0x98, 0xac, 0x60, 0xa0, 0x50, 0x5c}; // Original too

// One row per exe, link addresses.
struct Exe {
    const Layout* layout;
    uint32_t timestamp;
    // The two editors a player builds maps in. Catalog (what TMLoader's exe opens) derives from Free, same slots.
    // Puzzle, Simple and Terrain place blocks by other rules: left alone.
    uintptr_t freeEditorVtable, catalogEditorVtable;
    uintptr_t autoSave;     // CTrackMania::AutoSave()
    uintptr_t isValidCoord; // CGameCtnChallenge::IsValidCoord(GmNat3)
    uintptr_t getBlock;     // CGameCtnChallenge::GetBlockFromPlayField(GmNat3)
    uintptr_t blockAtPoint; // CGameCtnChallenge::GetBlockFromLocation(const GmIso4&)
    uintptr_t createBlock;  // CGameCtnChallenge::CreateBlock(info, GmNat3, dir, variant, ground, flag, skin)
    uintptr_t removeBlock;  // CTrackManiaEditor::RemoveBlock(CGameCtnBlock*, int)
    uintptr_t isOnGround;   // CGameCtnChallenge::IsBlockOnGround(info, GmNat3, ECardinalDir)
    uintptr_t unitCount;    // CGameCtnBlockInfo::GetNbBlockUnitInfos(ground)
    uintptr_t unitOffset;   // CGameCtnBlockInfo::GetRotatedOffset(unit, ECardinalDir, ground)
    uintptr_t getInfo;      // CGameCtnCollection::GetBlockInfo(index); old: CGameCtnArticle::GetNod(0)
    uintptr_t idString;     // CMwId::GetString()
    uintptr_t undo, redo;   // CTrackManiaEditor::ButtonUndoOnClick(), ButtonRedoOnClick(); old: the app's undo(int), 0
    uintptr_t updateBox;    // CGameOutlineBox::UpdateBox(CFastBuffer<ulong>&, GmNat3&)
    uintptr_t stringFree;   // destructor of a wide string
    uintptr_t emptyChars;   // CFastStringBase<wchar_t>::s_EmptyChars
    uint32_t autoSaveHandler, removeHandler, createHandler; // the address these functions push first
    uint32_t oldHash;       // old: FNV-1a over the first 20 bytes of every function of the row, instead of the handlers
    uintptr_t dirtyCall;    // global: the callback "a visual changed" {table, renderer, visualDirty}
    uintptr_t visualDirty;  // CVisionViewport::VisualOnPlugDirty(CPlugVisual*)
    // models at the cursor, as CGameCtnCursor::AddClipBlocksToCursor makes them
    uintptr_t getMobil;     // CGameCtnBlockInfo::GetMobil(ground, variant, 0)
    uintptr_t duplicate;    // CPlugTree::DuplicateRecursive()
    uintptr_t mobilLoc;     // static CGameCtnBlock::GetMobilLoc(GmIso4&, const GmNat3& at, dir, const GmNat3& size)
    uintptr_t pickDisable;  // CHmsItem::PickDisable()
};
constexpr Exe kExes[] = {
    // TMNF 2.11.26 and TMLoader 2.12.0
    {&kForever, 0x4d431494, 0xb3cd94, 0xb38734, 0x4bc7a0, 0x5aae30, 0x5ab210, 0x5ab4a0, 0x5a9e50, 0x4acb80, 0x5ad0a0, 0x6618e0, 0x661b30, 0x60cfa0, 0x935400,
     0x4a3e10, 0x4a3e60, 0x65b160, 0x5f4320, 0xbbf7dc, 0xa8c55e, 0xa8ba26, 0xa9d2c3, 0, 0xd6eb04, 0x956ba0,
     0x662190, 0x849860, 0x60acb0, 0x53bb20},
    // TMUF 2.11.26
    {&kForever, 0x4b9e8add, 0xb3cd8c, 0xb3872c, 0x4bc420, 0x5aaf80, 0x5ab3a0, 0x5ab630, 0x5a9fa0, 0x4ac910, 0x5ad230, 0x661810, 0x661a60, 0x60d0c0, 0x935290,
     0x4a3ba0, 0x4a3bf0, 0x65b080, 0x4f1030, 0xbbf7bc, 0xa8bf5e, 0xa8b426, 0xa9ccc3, 0, 0xd70164, 0x956ae0,
     0x6620c0, 0x8499c0, 0x60ae10, 0x53b950},
    // Nations ESWC, Sunrise, Original (the 4 GB flag doesn't matter). RemoveBlock is called through the vtable.
    {&kEswc, 0x5ce7272f, 0xaf1560, 0xaefb20, 0x732e60, 0x733b80, 0x733da0, 0x733fd0, 0x6f9df0, 0x75cab0, 0x735a70, 0x6e4f50, 0x6e50a0, 0x7ac4a0, 0x4940b0,
     0x733130, 0, 0x7a6230, 0x402530, 0xbb45d4, 0, 0, 0, 0xce255318, 0xca9248, 0x7eb200,
     0x6e4b70, 0x4ec450, 0x6e27e0, 0x441350},
    {&kSunrise, 0x5cc8f0cf, 0xa4c5c8, 0xa4aaf8, 0x827890, 0x82cb30, 0x82cd50, 0x82cf60, 0x810fd0, 0x8507c0, 0x82e970, 0x7facd0, 0x7fae20, 0x89aaa0, 0x43e6d0,
     0x827b60, 0, 0x894660, 0x401280, 0xabc0e8, 0, 0, 0, 0x0c896da3, 0xb8e0cc, 0x6d5c10,
     0x7fa8b0, 0x449700, 0x7f8510, 0x4bcc50},
    {&kSunrise, 0x5d337477, 0xa482c8, 0xa467f8, 0x825d60, 0x82aeb0, 0x82b0d0, 0x82b2e0, 0x80f4d0, 0x84eb90, 0x82ccf0, 0x7f9220, 0x7f9370, 0x898ea0, 0x43e8b0,
     0x826030, 0, 0x892a60, 0x401280, 0xab80e8, 0, 0, 0, 0xad7792e3, 0xb89324, 0x6d4f80,
     0x7f8e00, 0x4498f0, 0x7f6a60, 0x4bcba0},
};

// the same everywhere
constexpr size_t kArticleId = 0x18;
constexpr size_t kInfoId = 0x24;
constexpr size_t kCursorCoord = 0x14;
constexpr size_t kCursorDir = 0x3c;
constexpr size_t kBlockSkin = 0x20;
constexpr size_t kBlockInfo = 0x24;
constexpr uint32_t kFlagPillar = 0x4000;     // RemoveBlock takes the block on top instead
constexpr uint32_t kUsesLocation = 4, kLocationSet = 0x10000; // of a tree
constexpr size_t kOldEditorUndo = 0x94;      // what the older editors note before undo (1) and redo (0)

struct FastStringInt { uint32_t length; wchar_t* chars; };
struct FastBuffer { uint32_t count; void* data; uint32_t capacity; };

using AppFn = void(__thiscall*)(void* self);
using IsValidCoordFn = int(__thiscall*)(void* challenge, Coord at);
using GetBlockFn = void*(__thiscall*)(void* challenge, Coord at);
using BlockAtPointFn = void*(__thiscall*)(void* challenge, const float* iso);
using CreateBlockFn = void*(__thiscall*)(void* challenge, void* info, Coord at, uint32_t dir, uint32_t variant, int ground, int flag, void* skin);
using IsOnGroundFn = int(__thiscall*)(void* challenge, void* info, Coord at, uint32_t dir);
using UnitCountFn = uint32_t(__thiscall*)(void* info, int ground);
using UnitOffsetFn = Coord*(__thiscall*)(void* info, Coord* out, uint32_t unit, uint32_t dir, int ground);
using GetInfoFn = void*(__thiscall*)(void* collection, uint32_t index);
using IdStringFn = const char*(__thiscall*)(const void* id);
using CanPlaceFn = int(__thiscall*)(void* editor, void* info, Coord at, uint32_t dir, FastStringInt* why);
using PlaceFn = void*(__thiscall*)(void* editor, void* info, void* skin, Coord at, uint32_t dir, uint32_t variant, int flag);
using LinkRoadsFn = int(__thiscall*)(void* editor, Coord a, Coord b);
using RemoveFn = int(__thiscall*)(void* editor, void* block, int flag);
using StringFreeFn = void(__thiscall*)(FastStringInt* s);
using UpdateBoxFn = void(__thiscall*)(void* frame, FastBuffer* cells, Coord* size);
using WithIntFn = void(__thiscall*)(void* self, int value);
using GetNodFn = void*(__thiscall*)(void* article, int flag);
using GetMobilFn = void*(__thiscall*)(void* info, int ground, uint32_t variant, uint32_t sub);
using DuplicateFn = void*(__thiscall*)(void* tree);
using MobilLocFn = void(__cdecl*)(float* iso, const Coord* at, uint32_t dir, const Coord* size);
using CountFn = uint32_t(__thiscall*)(void* tree);
using ChildFn = void*(__thiscall*)(void* tree, uint32_t index);
using DeleteChildFn = void(__thiscall*)(void* tree, uint32_t index);
using AddChildFn = void(__thiscall*)(void* tree, void* child);

uintptr_t g_base = 0;        // where the exe really is (TMLoader's moves)
const Exe* g_exe = nullptr; // nullptr = not usable
const Layout* g_at = &kForever;
bool g_renderer = false;     // found at the last action

uintptr_t at(uintptr_t link) { return g_base + (link - kLinkBase); }
template <class T> T game(uintptr_t link) { return reinterpret_cast<T>(at(link)); }
template <class T> T& field(void* p, size_t off) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(p) + off); }
template <class T> T method(void* obj, size_t slot) { return reinterpret_cast<T>((*reinterpret_cast<uintptr_t**>(obj))[slot / 4]); }

Session g_look = {};
struct { void* challenge; void* collection; void* info; } g_held = {}; // the chosen block while the cursor is bare, with the map's reference on it

Result look(void* app, Session* s) {
    if (!g_exe) return Result::WrongExe;
    if (!app) return Result::NotInEditor;
    void* ed = field<void*>(app, g_at->appEditor);
    if (!ed) return Result::NotInEditor;
    const uintptr_t vtable = field<uintptr_t>(ed, 0);
    if (vtable != at(g_exe->freeEditorVtable) && vtable != at(g_exe->catalogEditorVtable)) return Result::NotInEditor;
    void* cursor = field<void*>(ed, g_at->editorCursor);
    s->app = app;
    s->editor = ed;
    s->challenge = field<void*>(ed, g_at->editorChallenge);
    if (!s->challenge || !cursor) return Result::NotInEditor;
    s->cursor = field<Coord>(cursor, kCursorCoord);
    s->dir = field<uint32_t>(cursor, kCursorDir) & 3;
    s->size = field<Coord>(s->challenge, g_at->challengeSize);
    s->chosen = field<void*>(s->challenge, g_at->challengeBlockInfo);
    s->bare = !s->chosen;
    if (g_held.challenge != s->challenge || g_held.collection != field<void*>(s->challenge, g_at->challengeCollection)) g_held = {}; // another map
    s->held = g_held.info != nullptr;
    if (s->bare) s->chosen = g_held.info;
    const int mode = field<int>(ed, g_at->editorBlocked);
    if (g_at->old ? mode != 4 && mode != 5 : mode != 0) return Result::Busy;
    return s->size.x && s->size.x <= 255 && s->size.y && s->size.y <= 255 && s->size.z && s->size.z <= 255 ? Result::Ok : Result::Failed;
}

Result runInside(void* app, Action action, void* user) {
    Session s = {};
    const Result r = look(app, &s);
    if (r == Result::Ok) action(s, user);
    return r;
}

Result press(void* app, bool back) {
    Session s = {};
    const Result r = look(app, &s);
    if (r != Result::Ok) return r;
    if (g_at->old) {
        field<int>(s.editor, kOldEditorUndo) = back;
        game<WithIntFn>(g_exe->undo)(app, back);
    } else {
        game<AppFn>(back ? g_exe->undo : g_exe->redo)(s.editor);
    }
    return r;
}

// The game hides its frame at every move of the cursor (UpdateRectBox without a rectangle being dragged). While a
// selection shows, the frame's own object answers "hide" with nothing: it gets a copy of its class's function table.
// The copy lives outside the DLL and is never freed, the game may still use it when it closes the editor.
constexpr size_t kTableSlots = 256;
uintptr_t* g_table = nullptr; // [0] type info, functions from [1]
uintptr_t* g_original = nullptr;

// Without a chosen block, as right after opening a map, the game shows a plain cursor.
void changeCursor(Session& s, void* user) {
    void*& now = field<void*>(s.challenge, g_at->challengeBlockInfo);
    if (*static_cast<bool*>(user)) {
        if (!now) return;
        g_held = {s.challenge, field<void*>(s.challenge, g_at->challengeCollection), now};
        now = nullptr;
    } else {
        if (!g_held.info) return;
        const bool back = !now; // the player may have chosen another one meanwhile
        if (back) now = g_held.info;
        g_held = {};
        if (!back) return;
    }
    method<WithIntFn>(s.editor, g_at->updateCursor)(s.editor, 1);
}

// CSceneMobil::GetTree, inlined
void* treeOf(void* mobil) {
    void* item = field<void*>(mobil, g_at->mobilItem);
    void* solid = item ? field<void*>(item, g_at->itemTree) : nullptr;
    return solid ? field<void*>(solid, g_at->treeRoot) : nullptr;
}

// The models of a copy at the cursor hang under the frame's own object: the game leaves that one alone, while it builds
// the model of its cursor anew at every move. They go with the editor if it closes.
bool g_models = false; // this exe has what they need
struct Hung {
    void* info;
    int ground;
    uint32_t variant;
    bool operator==(const Hung& o) const { return info == o.info && ground == o.ground && variant == o.variant; }
};
std::vector<Hung> g_hung;
void* g_hungAt = nullptr;  // the frame's object
uint32_t g_ownTrees = 0;   // what the frame itself has

void dropModels(void* mobil) {
    if (g_hungAt == mobil && !g_hung.empty()) {
        void* tree = treeOf(mobil);
        for (uint32_t n = method<CountFn>(tree, g_at->treeCount)(tree); n > g_ownTrees; n--) method<DeleteChildFn>(tree, g_at->treeDelete)(tree, n - 1);
    }
    g_hung.clear();
    g_hungAt = nullptr;
}

void hangModels(void* mobil, const std::vector<Model>& models, const std::vector<int>& ground) {
    void* tree = treeOf(mobil);
    if (!tree) return;
    std::vector<Hung> want;
    std::vector<const Model*> which;
    std::vector<void*> source;
    for (size_t i = 0; i < models.size(); i++) {
        const Model& m = models[i];
        Hung h = {m.info, ground[i], m.variant};
        void* from = game<GetMobilFn>(g_exe->getMobil)(m.info, h.ground, h.variant, 0);
        if (!from && h.variant) from = game<GetMobilFn>(g_exe->getMobil)(m.info, h.ground, h.variant = 0, 0);
        void* t = from ? treeOf(from) : nullptr;
        if (!t) continue;
        want.push_back(h);
        which.push_back(&m);
        source.push_back(t);
    }
    // the same blocks at another place only move
    if (g_hungAt != mobil || !(g_hung == want) || method<CountFn>(tree, g_at->treeCount)(tree) != g_ownTrees + want.size()) {
        dropModels(mobil);
        g_ownTrees = method<CountFn>(tree, g_at->treeCount)(tree);
        g_hungAt = mobil;
        for (size_t i = 0; i < want.size(); i++) {
            void* copy = game<DuplicateFn>(g_exe->duplicate)(source[i]);
            method<AddChildFn>(tree, g_at->treeAdd)(tree, copy);
            g_hung.push_back(want[i]);
        }
        game<AppFn>(g_exe->pickDisable)(field<void*>(mobil, g_at->mobilItem)); // the mouse means the map behind them
    }
    // the frame hangs a little above the ground, the models must not
    const bool moved = (field<uint32_t>(tree, g_at->treeFlags) & kUsesLocation) != 0;
    const float* frame = &field<float>(tree, g_at->treeLocation) + 9;
    for (size_t i = 0; i < want.size(); i++) {
        void* copy = method<ChildFn>(tree, g_at->treeChild)(tree, g_ownTrees + uint32_t(i));
        float iso[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
        const Coord size = field<Coord>(want[i].info, want[i].ground ? g_at->infoGroundSize : g_at->infoAirSize);
        game<MobilLocFn>(g_exe->mobilLoc)(iso, &which[i]->at, which[i]->dir, &size);
        for (int k = 0; moved && k < 3; k++) iso[9 + k] -= frame[k];
        memcpy(&field<float>(copy, g_at->treeLocation), iso, sizeof(iso)); // CPlugTree::SetLocation and SetUseLocation
        field<uint32_t>(copy, g_at->treeFlags) |= kUsesLocation | kLocationSet;
    }
}

void hideFrame(void* mobil) {
    if (g_table && field<uintptr_t*>(mobil, 0) == g_table + 1) field<uintptr_t*>(mobil, 0) = g_original;
    method<AppFn>(mobil, g_at->mobilHide)(mobil);
}

void keepFrame(void* mobil) {
    method<AppFn>(mobil, g_at->mobilShow)(mobil);
    uintptr_t* table = field<uintptr_t*>(mobil, 0);
    if (!g_table) {
        auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!page) return;
        uintptr_t* t = reinterpret_cast<uintptr_t*>(page);
        memcpy(t, table - 1, (kTableSlots + 1) * sizeof(uintptr_t));
        uint8_t* nothing = page + 2048;
        *nothing = 0xc3; // ret
        t[1 + g_at->mobilHide / 4] = reinterpret_cast<uintptr_t>(nothing);
        DWORD old = 0;
        if (!VirtualProtect(page, 4096, PAGE_EXECUTE_READ, &old)) return;
        g_original = table;
        g_table = t;
    }
    if (table == g_original) field<uintptr_t*>(mobil, 0) = g_table + 1;
}

bool showFrame(void* app, const Cells* cells, Colour colour, bool models) {
    Session s = {};
    const Result r = look(app, &s);
    if (r != Result::Ok && !(r == Result::Busy && !cells)) return r != Result::Failed; // hiding also works while busy
    void* frame = field<void*>(s.editor, g_at->editorFrame);
    void* mobil = field<void*>(s.editor, g_at->editorFrameMobil);
    if (!frame || !mobil) return false;
    if (!models) dropModels(mobil);
    if (!cells || cells->size().x != s.size.x || cells->size().y != s.size.y || cells->size().z != s.size.z) {
        hideFrame(mobil);
        return true;
    }
    std::vector<uint32_t> filled;
    filled.reserve(size_t(s.size.x) * s.size.y * s.size.z);
    for (uint32_t x = 0; x < s.size.x; x++)
        for (uint32_t y = 0; y < s.size.y; y++)
            for (uint32_t z = 0; z < s.size.z; z++) filled.push_back(cells->has({x, y, z}));
    FastBuffer b = {static_cast<uint32_t>(filled.size()), filled.data(), static_cast<uint32_t>(filled.size())};
    Coord size = s.size;
    static const float kColours[4][4] = {{0.05f, 0.45f, 0.9f, 1.0f}, {0.1f, 0.8f, 0.15f, 1.0f}, {0.95f, 0.8f, 0.05f, 1.0f}, {0.9f, 0.12f, 0.08f, 1.0f}};
    memcpy(&field<float>(frame, 0x30), kColours[int(colour)], sizeof(kColours[0]));
    game<UpdateBoxFn>(g_exe->updateBox)(frame, &b, &size);
    void* tree = treeOf(mobil);
    method<WithIntFn>(tree, g_at->treeUpdate)(tree, 0);
    keepFrame(mobil);
    return true;
}

// First bytes of a function that push the address of its exception handler (it moves with the exe).
bool startsWithHandler(uintptr_t link, uint32_t handler) {
    uint8_t want[8] = {0x6a, 0xff, 0x68, 0, 0, 0, 0, 0x64};
    handler += static_cast<uint32_t>(g_base - kLinkBase);
    memcpy(want + 3, &handler, 4);
    return memcmp(reinterpret_cast<const void*>(at(link)), want, sizeof(want)) == 0;
}

bool startsWith(uintptr_t link, const uint8_t (&want)[8]) { return memcmp(reinterpret_cast<const void*>(at(link)), want, sizeof(want)) == 0; }

bool matchesOld(const Exe& e) {
    if (g_base != kLinkBase) return false; // these exes are never moved
    uint32_t h = 0x811c9dc5;
    for (uintptr_t f : {e.autoSave, e.undo, e.isValidCoord, e.getBlock, e.createBlock, e.removeBlock, e.isOnGround, e.unitCount, e.unitOffset, e.getInfo,
                        e.idString, e.updateBox, e.stringFree, e.blockAtPoint})
        for (int i = 0; i < 20; i++) h = (h ^ reinterpret_cast<const uint8_t*>(f)[i]) * 0x01000193;
    return h == e.oldHash;
}

// The four functions of the models, compared by their first 12 bytes: up to there no address of the exe is in them.
bool hasModels(const Exe& e) {
    static const uint8_t kGetMobil[] = {0x8b, 0x44, 0x24, 0x08, 0x8b, 0x54, 0x24, 0x04};
    const auto same = [](uintptr_t f, const uint8_t* want, size_t n) { return memcmp(reinterpret_cast<const void*>(at(f)), want, n) == 0; };
    static const uint8_t kDuplicate[] = {0x8b, 0x01, 0x8b, 0x90, 0xc8, 0, 0, 0, 0x56, 0x6a, 0x00, 0x6a}, kDuplicateOld[] = {0x8b, 0x01, 0x56, 0x6a, 0x00, 0x6a, 0x01, 0x68};
    static const uint8_t kLoc[] = {0x8b, 0x44, 0x24, 0x08, 0x8b, 0x10, 0xdb, 0x00, 0x85, 0xd2}, kLocOld[] = {0x83, 0xec, 0x08, 0x8b, 0x44, 0x24, 0x10, 0x8b, 0x08};
    static const uint8_t kPick[] = {0x51, 0x8b, 0x41, 0x14, 0x56, 0x8b, 0x70, 0x64};
    const uint8_t kPickOld[] = {0x51, 0x8b, 0x41, uint8_t(e.layout->itemTree), 0x56, 0x8b, 0x70, uint8_t(e.layout->treeRoot)};
    const bool old = e.layout->old;
    return same(e.getMobil, kGetMobil, sizeof(kGetMobil)) && (old ? same(e.duplicate, kDuplicateOld, sizeof(kDuplicateOld)) : same(e.duplicate, kDuplicate, sizeof(kDuplicate))) &&
           (old ? same(e.mobilLoc, kLocOld, sizeof(kLocOld)) : same(e.mobilLoc, kLoc, sizeof(kLoc))) && (old ? same(e.pickDisable, kPickOld, sizeof(kPickOld)) : same(e.pickDisable, kPick, sizeof(kPick)));
}

bool matches(const Exe& e) {
    if (e.layout->old) return matchesOld(e);
    return startsWithHandler(e.autoSave, e.autoSaveHandler) && startsWithHandler(e.removeBlock, e.removeHandler) &&
           startsWithHandler(e.createBlock, e.createHandler) &&
           startsWith(e.isValidCoord, {0x8b, 0x44, 0x24, 0x04, 0x3b, 0x81, 0xa8, 0x00}) &&
           startsWith(e.getBlock, {0x53, 0x8b, 0x5c, 0x24, 0x10, 0x55, 0x56, 0x8b}) &&
           startsWith(e.blockAtPoint, {0x83, 0xec, 0x20, 0x53, 0x55, 0x56, 0x57, 0x8b}) &&
           startsWith(e.isOnGround, {0x83, 0xec, 0x20, 0x53, 0x8b, 0x5c, 0x24, 0x28}) &&
           startsWith(e.unitCount, {0x83, 0x7c, 0x24, 0x04, 0x00, 0x74, 0x0e, 0x81}) &&
           startsWith(e.unitOffset, {0x8b, 0x44, 0x24, 0x08, 0x83, 0xec, 0x0c, 0x53}) &&
           startsWith(e.getInfo, {0x8b, 0x44, 0x24, 0x04, 0x50, 0x83, 0xc1, 0x50}) &&
           startsWith(e.idString, {0x8b, 0x01, 0x8b, 0xc8, 0x81, 0xe1, 0x00, 0x00}) &&
           startsWith(e.undo, {0x83, 0xec, 0x08, 0x83, 0xb9, 0x7c, 0x04, 0x00}) &&
           startsWith(e.redo, {0x83, 0xec, 0x08, 0x83, 0xb9, 0x7c, 0x04, 0x00}) &&
           startsWith(e.updateBox, {0x81, 0xec, 0xe0, 0x00, 0x00, 0x00, 0x53, 0x55}) &&
           startsWith(e.stringFree, {0x56, 0x8b, 0xf1, 0x8b, 0x46, 0x04, 0x3b, 0x05});
}

} // namespace

const char* text(Result r) {
    switch (r) {
    case Result::Ok: return "Done";
    case Result::WrongExe: return "Not supported in this game";
    case Result::NotInEditor: return "Open the track editor first";
    case Result::Busy: return "Leave the current editor mode first";
    default: return "The game refused";
    }
}

bool init(uintptr_t exeBase, uint32_t exeTimestamp) {
    g_exe = nullptr;
    g_base = exeBase;
    if (!exeBase) return false;
    __try {
        for (const Exe& e : kExes)
            if (e.timestamp == exeTimestamp && matches(e)) { g_exe = &e; g_at = e.layout; g_models = hasModels(e); }
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_exe = nullptr; }
    return g_exe != nullptr;
}

std::vector<std::string> Session::names() {
    std::vector<std::string> out;
    void* collection = field<void*>(challenge, g_at->challengeCollection);
    if (!collection) return out;
    const uint32_t n = field<uint32_t>(collection, g_at->collectionArticles);
    void** articles = field<void**>(collection, g_at->collectionArticles + 4);
    for (uint32_t i = 0; i < n; i++) { // an entry for each article: the index is the game's
        const char* s = articles[i] ? game<IdStringFn>(g_exe->idString)(&field<uint32_t>(articles[i], kArticleId)) : nullptr;
        out.push_back(s ? s : "");
    }
    return out;
}

void* Session::info(size_t nameIndex) {
    void* collection = field<void*>(challenge, g_at->challengeCollection);
    if (!collection || nameIndex >= field<uint32_t>(collection, g_at->collectionArticles)) return nullptr;
    if (!g_at->old) return game<GetInfoFn>(g_exe->getInfo)(collection, static_cast<uint32_t>(nameIndex));
    void* article = field<void**>(collection, g_at->collectionArticles + 4)[nameIndex];
    return article ? game<GetNodFn>(g_exe->getInfo)(article, 0) : nullptr;
}

std::string Session::name(void* i) {
    const char* s = i ? game<IdStringFn>(g_exe->idString)(&field<uint32_t>(i, kInfoId)) : nullptr;
    return s ? s : "";
}

uint32_t Session::type(void* i) { return field<uint32_t>(i, g_at->infoType); }

uint32_t Session::blockCount() { return field<uint32_t>(challenge, g_at->challengeBlocks); }

namespace {
bool read(void* b, Block* out) {
    void* bi = b ? field<void*>(b, kBlockInfo) : nullptr;
    if (!bi || !placeable(field<uint32_t>(bi, g_at->infoType)) || (field<uint32_t>(b, g_at->blockFlags) & kFlagPillar)) return false;
    *out = {b, bi, field<void*>(b, kBlockSkin), field<Coord>(b, g_at->blockCoord), field<uint32_t>(b, g_at->blockDir) & 3, field<uint32_t>(b, g_at->blockFlags)};
    return true;
}
} // namespace

void* Session::newest() {
    const uint32_t n = blockCount();
    return n ? field<void**>(challenge, g_at->challengeBlocks + 4)[n - 1] : nullptr;
}

bool Session::placedAfter(void* since, Block* out) {
    const uint32_t n = blockCount();
    void** list = field<void**>(challenge, g_at->challengeBlocks + 4);
    Block best = {}, b = {};
    bool any = false, known = false;
    for (uint32_t i = n; i-- > 0 && n - i <= 64;) {
        if (list[i] == since) { known = true; break; }
        if (!read(list[i], &b)) continue;
        // a block at the cursor is the one, others came with it
        const bool here = same(b.at, cursor);
        if (here && b.info == chosen) { *out = b; return true; }
        if (!any) best = b;
        any = true;
    }
    if (any && known) *out = best;
    return any && known; // "since" is gone when it was replaced: then only the cursor tells
}

std::vector<Block> Session::blocks() {
    std::vector<Block> out;
    const uint32_t n = field<uint32_t>(challenge, g_at->challengeBlocks);
    void** list = field<void**>(challenge, g_at->challengeBlocks + 4);
    for (uint32_t i = 0; i < n; i++) {
        Block b = {};
        if (read(list[i], &b)) out.push_back(b);
    }
    return out;
}

bool Session::valid(Coord c) { return game<IsValidCoordFn>(g_exe->isValidCoord)(challenge, c) != 0; }

// 1: the block uses its ground version here. A block may have only one of the two.
int Session::ground(void* i, Coord c, uint32_t d) {
    const int g = game<IsOnGroundFn>(g_exe->isOnGround)(challenge, i, c, d) != 0;
    return game<UnitCountFn>(g_exe->unitCount)(i, g) ? g : !g;
}

void Session::units(void* i, Coord origin, uint32_t d, std::vector<Coord>* out) {
    out->clear();
    const int g = ground(i, origin, d);
    const uint32_t n = game<UnitCountFn>(g_exe->unitCount)(i, g);
    for (uint32_t u = 0; u < n; u++) {
        Coord o = {};
        game<UnitOffsetFn>(g_exe->unitOffset)(i, &o, u, d, g);
        out->push_back({origin.x + o.x, origin.y + o.y, origin.z + o.z});
    }
}

namespace {
int noteFault(EXCEPTION_POINTERS* e);
bool g_noPick = false; // it failed once: marking goes on with the cursor's cell

void* pick(void* editor, void* challenge) {
    void* p = editor;
    for (size_t step : g_at->pick)
        if (!(p = field<void*>(p, step))) return nullptr;
    if (!field<uint32_t>(p, g_at->pickValid)) return nullptr;
    const float* point = &field<float>(p, g_at->pickPoint);
    const float iso[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, point[0], point[1], point[2]};
    return game<BlockAtPointFn>(g_exe->blockAtPoint)(challenge, iso);
}
// Only reads: a failure here must not stop the tools.
void* pickSafe(void* editor, void* challenge) {
    if (g_noPick) return nullptr;
    __try { return pick(editor, challenge); } __except (noteFault(GetExceptionInformation())) { g_noPick = true; return nullptr; }
}
} // namespace

bool Session::underMouse(Block* out) {
    void* b = pickSafe(editor, challenge);
    return b && read(b, out);
}

namespace {
// Only something to look at: when it fails, pasting goes on with the frame alone.
bool hangSafe(void* mobil, const std::vector<Model>& models, const std::vector<int>& ground) {
    __try { hangModels(mobil, models, ground); return true; } __except (noteFault(GetExceptionInformation())) { return false; }
}
} // namespace

void Session::show(const std::vector<Model>& models) {
    void* mobil = field<void*>(editor, g_at->editorFrameMobil);
    if (!g_models || !mobil) return;
    std::vector<int> on;
    for (const Model& m : models) on.push_back(ground(m.info, m.at, m.dir));
    g_models = hangSafe(mobil, models, on);
}

void* Session::blockAt(Coord c) { return valid(c) ? game<GetBlockFn>(g_exe->getBlock)(challenge, c) : nullptr; }

bool Session::fits(void* i, Coord c, uint32_t d) {
    if (!valid(c)) return false;
    FastStringInt text = {0, *game<wchar_t**>(g_exe->emptyChars)};
    const int can = method<CanPlaceFn>(editor, g_at->canPlace)(editor, i, c, d, &text);
    if (!can && text.length && text.length < 200) {
        char utf8[512] = "";
        WideCharToMultiByte(CP_UTF8, 0, text.chars, int(text.length), utf8, sizeof(utf8) - 1, nullptr, nullptr);
        why = utf8;
    }
    game<StringFreeFn>(g_exe->stringFree)(&text);
    return can != 0;
}

bool Session::place(void* i, void* skin, Coord c, uint32_t d) {
    if (!fits(i, c, d)) return false;
    return method<PlaceFn>(editor, g_at->place)(editor, i, skin, c, d, 0, 0) != nullptr;
}

bool Session::placeInto(void* i, void* skin, Coord c, uint32_t d, uint32_t flags) {
    std::vector<Coord> cells;
    if (!valid(c)) return false;
    units(i, c, d, &cells);
    if (cells.empty()) return false;
    for (Coord u : cells)
        if (!valid(u)) return false;
    return game<CreateBlockFn>(g_exe->createBlock)(challenge, i, c, d, flags & 0x3f, ground(i, c, d), (flags >> 13) & 1, skin) != nullptr;
}

bool Session::join(Coord a, Coord b) { return valid(a) && valid(b) && method<LinkRoadsFn>(editor, g_at->linkRoads)(editor, a, b) != 0; }

bool Session::remove(void* node) { return method<RemoveFn>(editor, g_at->remove)(editor, node, 1) != 0; }

void Session::keep(void* skin) { if (skin) field<uint32_t>(skin, 4)++; } // CMwNod::MwAddRef

void Session::drop(void* skin) { if (skin && field<uint32_t>(skin, 4) > 1) field<uint32_t>(skin, 4)--; }

void Session::finish() {
    game<AppFn>(g_exe->autoSave)(app);
    method<AppFn>(editor, g_at->modified)(editor);
    method<AppFn>(app, g_at->showBlocks)(app);
}

namespace {
struct Fault {
    uint32_t code;
    uintptr_t address, touched;
    uintptr_t calls[24]; // return addresses into the game, innermost first
    int count;
};
Fault g_fault = {};

bool isReturn(uintptr_t v, uintptr_t from, uintptr_t to) {
    if (v < from + 8 || v >= to) return false;
    const uint8_t* p = reinterpret_cast<const uint8_t*>(v);
    return p[-5] == 0xe8 || (p[-2] == 0xff && (p[-1] & 0x38) == 0x10) || (p[-3] == 0xff && (p[-2] & 0x38) == 0x10) || (p[-6] == 0xff && (p[-5] & 0x38) == 0x10);
}

// Runs while the exception is open: only plain reads, nothing allocated.
int noteFault(EXCEPTION_POINTERS* e) {
    const EXCEPTION_RECORD* r = e->ExceptionRecord;
    g_fault = {};
    g_fault.code = r->ExceptionCode;
    g_fault.address = reinterpret_cast<uintptr_t>(r->ExceptionAddress);
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters > 1) g_fault.touched = r->ExceptionInformation[1];
    __try {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_base);
        const auto* pe = reinterpret_cast<const IMAGE_NT_HEADERS32*>(g_base + dos->e_lfanew);
        const uintptr_t from = g_base + pe->OptionalHeader.BaseOfCode, to = from + pe->OptionalHeader.SizeOfCode;
        const auto* stack = reinterpret_cast<const uintptr_t*>(e->ContextRecord->Esp);
        const auto* end = reinterpret_cast<const uintptr_t*>(reinterpret_cast<const NT_TIB*>(NtCurrentTeb())->StackBase);
        for (int i = 0; i < 4096 && stack + i < end && g_fault.count < 24; i++)
            if (isReturn(stack[i], from, to)) g_fault.calls[g_fault.count++] = stack[i];
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return EXCEPTION_EXECUTE_HANDLER;
}
} // namespace

std::string lastFault() {
    if (!g_fault.code) return "";
    // addresses as in the exe on disk
    char b[64];
    snprintf(b, sizeof(b), "exception %08x at %08x", g_fault.code, unsigned(g_fault.address - g_base + kLinkBase));
    std::string t = b;
    if (g_fault.code == EXCEPTION_ACCESS_VIOLATION) { snprintf(b, sizeof(b), " touching %08x", unsigned(g_fault.touched)); t += b; }
    t += ", calls";
    for (int i = 0; i < g_fault.count; i++) { snprintf(b, sizeof(b), " %x", unsigned(g_fault.calls[i] - g_base + kLinkBase)); t += b; }
    return t;
}

// The tools work during Present, and there the renderer still counts as drawing: every change of a model is then
// uploaded at once. The game empties a model's vertices halfway through placing a block and uploads later; at once means
// a vertex buffer of 0 bytes and a crash (Sunrise 2026-12-25). Its own editor builds between two frames, where changes
// wait for the next one. So the renderer is told that no frame is being drawn while the tools work on the map.
uint32_t* leaveFrame() {
    __try {
        void* call = *game<void**>(g_exe->dirtyCall);
        g_renderer = call && field<uintptr_t>(call, 8) == at(g_exe->visualDirty);
        if (!g_renderer) return nullptr;
        uint32_t* in = &field<uint32_t>(field<void*>(call, 4), g_at->inFrame);
        if (*in != 1) return nullptr;
        *in = 0;
        return in;
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_renderer = false; return nullptr; }
}
void enterFrame(uint32_t* in) { if (in) *in = 1; }

Result run(void* app, Action action, void* user) {
    uint32_t* frame = leaveFrame();
    Result r;
    __try { r = runInside(app, action, user); } __except (noteFault(GetExceptionInformation())) { r = Result::Failed; }
    enterFrame(frame);
    return r;
}
bool rendererFound() { return g_renderer; }
Result undo(void* app) {
    uint32_t* frame = leaveFrame();
    Result r;
    __try { r = press(app, true); } __except (noteFault(GetExceptionInformation())) { r = Result::Failed; }
    enterFrame(frame);
    return r;
}
Result redo(void* app) {
    uint32_t* frame = leaveFrame();
    Result r;
    __try { r = press(app, false); } __except (noteFault(GetExceptionInformation())) { r = Result::Failed; }
    enterFrame(frame);
    return r;
}
void newMap() { g_held = {}; g_hung.clear(); g_hungAt = nullptr; }
Result bareCursor(void* app, bool on) { return run(app, changeCursor, &on); }
bool outline(void* app, const Cells* cells, Colour colour, bool models) {
    uint32_t* frame = leaveFrame();
    bool ok;
    __try { ok = showFrame(app, cells, colour, models); } __except (noteFault(GetExceptionInformation())) { ok = false; }
    enterFrame(frame);
    return ok;
}
Coord mapSize(void* app) {
    __try {
        Session* s = &g_look;
        return look(app, s) == Result::Ok ? s->size : Coord{0, 0, 0};
    } __except (EXCEPTION_EXECUTE_HANDLER) { return {0, 0, 0}; }
}

} // namespace editor

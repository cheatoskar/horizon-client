// How the game itself does it (CTrackManiaEditorFree::TreatInput 0x477a50, a click with a block and with the eraser):
//   place:  CanPlaceBlock, PlaceBlockSimple (= PlaceBlock with the chosen block) at the cursor, CTrackMania::AutoSave
//   remove: GetBlockFromPlayField, RemoveBlock, AutoSave
//   both:   PlayfieldModified, then CGameCtnApp::UpdateBlockMobils and UpdateIconsStyle
// AutoSave stores the whole map as one undo step, so many blocks followed by one AutoSave are one step.
// UpdateBlockMobils moves new blocks from the map's waiting list into the scene: without it they exist unseen.
#include "editor.h"

#include <string.h>
#include <windows.h>

namespace editor {
namespace {

constexpr uintptr_t kLinkBase = 0x400000;

// One row per exe, link addresses. The members and vtable slots below are the same in both.
struct Exe {
    uint32_t timestamp;
    // The two editors a player builds maps in. Catalog (what TMLoader's exe opens) derives from Free, same slots.
    // Puzzle, Simple and Terrain place blocks by other rules: left alone.
    uintptr_t freeEditorVtable, catalogEditorVtable;
    uintptr_t autoSave;     // CTrackMania::AutoSave()
    uintptr_t isValidCoord; // CGameCtnChallenge::IsValidCoord(GmNat3)
    uintptr_t getBlock;     // CGameCtnChallenge::GetBlockFromPlayField(GmNat3)
    uintptr_t createBlock;  // CGameCtnChallenge::CreateBlock(info, GmNat3, dir, variant, ground, flag, skin)
    uintptr_t removeBlock;  // CTrackManiaEditor::RemoveBlock(CGameCtnBlock*, int)
    uintptr_t isOnGround;   // CGameCtnChallenge::IsBlockOnGround(info, GmNat3, ECardinalDir)
    uintptr_t unitCount;    // CGameCtnBlockInfo::GetNbBlockUnitInfos(ground)
    uintptr_t unitOffset;   // CGameCtnBlockInfo::GetRotatedOffset(unit, ECardinalDir, ground)
    uintptr_t getInfo;      // CGameCtnCollection::GetBlockInfo(index)
    uintptr_t idString;     // CMwId::GetString()
    uintptr_t undo, redo;   // CTrackManiaEditor::ButtonUndoOnClick(), ButtonRedoOnClick()
    uintptr_t updateBox;    // CGameOutlineBox::UpdateBox(CFastBuffer<ulong>&, GmNat3&)
    uintptr_t stringFree;   // destructor of a wide string
    uintptr_t emptyChars;   // CFastStringBase<wchar_t>::s_EmptyChars
    uint32_t autoSaveHandler, removeHandler, createHandler; // the address these functions push first
};
constexpr Exe kExes[] = {
    // TMNF 2.11.26 and TMLoader 2.12.0
    {0x4d431494, 0xb3cd94, 0xb38734, 0x4bc7a0, 0x5aae30, 0x5ab210, 0x5a9e50, 0x4acb80, 0x5ad0a0, 0x6618e0, 0x661b30, 0x60cfa0, 0x935400,
     0x4a3e10, 0x4a3e60, 0x65b160, 0x5f4320, 0xbbf7dc, 0xa8c55e, 0xa8ba26, 0xa9d2c3},
    // TMUF 2.11.26
    {0x4b9e8add, 0xb3cd8c, 0xb3872c, 0x4bc420, 0x5aaf80, 0x5ab3a0, 0x5a9fa0, 0x4ac910, 0x5ad230, 0x661810, 0x661a60, 0x60d0c0, 0x935290,
     0x4a3ba0, 0x4a3bf0, 0x65b080, 0x4f1030, 0xbbf7bc, 0xa8bf5e, 0xa8b426, 0xa9ccc3},
};

// vtable slots
constexpr size_t kSlotModified = 0xb4 / 4;    // editor: PlayfieldModified()
constexpr size_t kSlotCanPlace = 0xe8 / 4;    // editor: CanPlaceBlock(info, GmNat3, dir, CFastStringInt&)
constexpr size_t kSlotPlace = 0x10c / 4;      // editor: PlaceBlock(info, skin, GmNat3, dir, variant, flag)
constexpr size_t kSlotRemove = 0x114 / 4;     // editor: RemoveBlock(block, 1)
constexpr size_t kSlotShowBlocks = 0x98 / 4;  // app: UpdateBlockMobils()
constexpr size_t kSlotTreeUpdate = 0xbc / 4;  // the frame's tree, called with 0 after UpdateBox
constexpr size_t kSlotMobilShow = 0x100 / 4;  // the frame's mobil
constexpr size_t kSlotMobilHide = 0x104 / 4;

// members
constexpr size_t kAppEditor = 0x414;
constexpr size_t kEditorChallenge = 0x20;
constexpr size_t kEditorCursor = 0xbc;
constexpr size_t kEditorFrame = 0x3fc;       // CGameOutlineBox, colour at +0x30
constexpr size_t kEditorFrameMobil = 0x400;
constexpr size_t kEditorBlocked = 0x47c;     // not 0: ButtonUndoOnClick only shows a hint
constexpr size_t kChallengeBlocks = 0x54;    // {count, blocks}
constexpr size_t kChallengeCollection = 0x90;
constexpr size_t kChallengeBlockInfo = 0x94;
constexpr size_t kChallengeSize = 0xa8;
constexpr size_t kCollectionArticles = 0x50; // {count, articles}
constexpr size_t kArticleId = 0x18;
constexpr size_t kInfoId = 0x24;
constexpr size_t kInfoType = 0x7c;
constexpr size_t kCursorCoord = 0x14;
constexpr size_t kCursorDir = 0x3c;
constexpr size_t kBlockSkin = 0x20;
constexpr size_t kBlockInfo = 0x24;
constexpr size_t kBlockCoord = 0x48;
constexpr size_t kBlockDir = 0x54;
constexpr size_t kBlockFlags = 0x60;         // 0..5 variant, 12 on the ground, 13 the flag, 14 pillar
constexpr uint32_t kFlagPillar = 0x4000;     // RemoveBlock takes the block on top instead

struct FastStringInt { uint32_t length; wchar_t* chars; };
struct FastBuffer { uint32_t count; void* data; uint32_t capacity; };

using AppFn = void(__thiscall*)(void* self);
using IsValidCoordFn = int(__thiscall*)(void* challenge, Coord at);
using GetBlockFn = void*(__thiscall*)(void* challenge, Coord at);
using CreateBlockFn = void*(__thiscall*)(void* challenge, void* info, Coord at, uint32_t dir, uint32_t variant, int ground, int flag, void* skin);
using IsOnGroundFn = int(__thiscall*)(void* challenge, void* info, Coord at, uint32_t dir);
using UnitCountFn = uint32_t(__thiscall*)(void* info, int ground);
using UnitOffsetFn = Coord*(__thiscall*)(void* info, Coord* out, uint32_t unit, uint32_t dir, int ground);
using GetInfoFn = void*(__thiscall*)(void* collection, uint32_t index);
using IdStringFn = const char*(__thiscall*)(const void* id);
using CanPlaceFn = int(__thiscall*)(void* editor, void* info, Coord at, uint32_t dir, FastStringInt* why);
using PlaceFn = void*(__thiscall*)(void* editor, void* info, void* skin, Coord at, uint32_t dir, uint32_t variant, int flag);
using RemoveFn = int(__thiscall*)(void* editor, void* block, int flag);
using StringFreeFn = void(__thiscall*)(FastStringInt* s);
using UpdateBoxFn = void(__thiscall*)(void* frame, FastBuffer* cells, Coord* size);
using WithZeroFn = void(__thiscall*)(void* self, int zero);

uintptr_t g_base = 0;        // where the exe really is (TMLoader's moves)
const Exe* g_exe = nullptr; // nullptr = not usable

uintptr_t at(uintptr_t link) { return g_base + (link - kLinkBase); }
template <class T> T game(uintptr_t link) { return reinterpret_cast<T>(at(link)); }
template <class T> T& field(void* p, size_t off) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(p) + off); }
template <class T> T method(void* obj, size_t slot) { return reinterpret_cast<T>((*reinterpret_cast<uintptr_t**>(obj))[slot]); }

Session g_look = {};

Result look(void* app, Session* s) {
    if (!g_exe) return Result::WrongExe;
    if (!app) return Result::NotInEditor;
    void* ed = field<void*>(app, kAppEditor);
    if (!ed) return Result::NotInEditor;
    const uintptr_t vtable = field<uintptr_t>(ed, 0);
    if (vtable != at(g_exe->freeEditorVtable) && vtable != at(g_exe->catalogEditorVtable)) return Result::NotInEditor;
    void* cursor = field<void*>(ed, kEditorCursor);
    s->app = app;
    s->editor = ed;
    s->challenge = field<void*>(ed, kEditorChallenge);
    if (!s->challenge || !cursor) return Result::NotInEditor;
    s->cursor = field<Coord>(cursor, kCursorCoord);
    s->dir = field<uint32_t>(cursor, kCursorDir) & 3;
    s->size = field<Coord>(s->challenge, kChallengeSize);
    s->chosen = field<void*>(s->challenge, kChallengeBlockInfo);
    if (field<int>(ed, kEditorBlocked)) return Result::Busy;
    return s->size.x && s->size.x <= 255 && s->size.y && s->size.y <= 255 && s->size.z && s->size.z <= 255 ? Result::Ok : Result::Failed;
}

Result runInside(void* app, Action action, void* user) {
    Session s = {};
    const Result r = look(app, &s);
    if (r == Result::Ok) action(s, user);
    return r;
}

Result press(void* app, uintptr_t button) {
    Session s = {};
    const Result r = look(app, &s);
    if (r == Result::Ok) game<AppFn>(button)(s.editor);
    return r;
}

// The game hides its frame at every move of the cursor (UpdateRectBox without a rectangle being dragged). While a
// selection shows, the frame's own object answers "hide" with nothing: it gets a copy of its class's function table.
// The copy lives outside the DLL and is never freed, the game may still use it when it closes the editor.
constexpr size_t kTableSlots = 256;
uintptr_t* g_table = nullptr; // [0] type info, functions from [1]
uintptr_t* g_original = nullptr;

void hideFrame(void* mobil) {
    if (g_table && field<uintptr_t*>(mobil, 0) == g_table + 1) field<uintptr_t*>(mobil, 0) = g_original;
    method<AppFn>(mobil, kSlotMobilHide)(mobil);
}

void keepFrame(void* mobil) {
    method<AppFn>(mobil, kSlotMobilShow)(mobil);
    uintptr_t* table = field<uintptr_t*>(mobil, 0);
    if (!g_table) {
        auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!page) return;
        uintptr_t* t = reinterpret_cast<uintptr_t*>(page);
        memcpy(t, table - 1, (kTableSlots + 1) * sizeof(uintptr_t));
        uint8_t* nothing = page + 2048;
        *nothing = 0xc3; // ret
        t[1 + kSlotMobilHide] = reinterpret_cast<uintptr_t>(nothing);
        DWORD old = 0;
        if (!VirtualProtect(page, 4096, PAGE_EXECUTE_READ, &old)) return;
        g_original = table;
        g_table = t;
    }
    if (table == g_original) field<uintptr_t*>(mobil, 0) = g_table + 1;
}

bool showFrame(void* app, const Cells* cells) {
    Session s = {};
    const Result r = look(app, &s);
    if (r != Result::Ok && !(r == Result::Busy && !cells)) return r != Result::Failed; // hiding also works while busy
    void* frame = field<void*>(s.editor, kEditorFrame);
    void* mobil = field<void*>(s.editor, kEditorFrameMobil);
    if (!frame || !mobil) return false;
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
    static const float kColour[4] = {0.05f, 0.45f, 0.9f, 1.0f};
    memcpy(&field<float>(frame, 0x30), kColour, sizeof(kColour));
    game<UpdateBoxFn>(g_exe->updateBox)(frame, &b, &size);
    // CSceneMobil::GetTree, inlined
    void* tree = field<void*>(field<void*>(field<void*>(mobil, 0x28), 0x14), 0x64);
    method<WithZeroFn>(tree, kSlotTreeUpdate)(tree, 0);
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

bool matches(const Exe& e) {
    return startsWithHandler(e.autoSave, e.autoSaveHandler) && startsWithHandler(e.removeBlock, e.removeHandler) &&
           startsWithHandler(e.createBlock, e.createHandler) &&
           startsWith(e.isValidCoord, {0x8b, 0x44, 0x24, 0x04, 0x3b, 0x81, 0xa8, 0x00}) &&
           startsWith(e.getBlock, {0x53, 0x8b, 0x5c, 0x24, 0x10, 0x55, 0x56, 0x8b}) &&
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
            if (e.timestamp == exeTimestamp && matches(e)) g_exe = &e;
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_exe = nullptr; }
    return g_exe != nullptr;
}

std::vector<std::string> Session::names() {
    std::vector<std::string> out;
    void* collection = field<void*>(challenge, kChallengeCollection);
    if (!collection) return out;
    const uint32_t n = field<uint32_t>(collection, kCollectionArticles);
    void** articles = field<void**>(collection, kCollectionArticles + 4);
    for (uint32_t i = 0; i < n; i++) { // an entry for each article: the index is the game's
        const char* s = articles[i] ? game<IdStringFn>(g_exe->idString)(&field<uint32_t>(articles[i], kArticleId)) : nullptr;
        out.push_back(s ? s : "");
    }
    return out;
}

void* Session::info(size_t nameIndex) {
    void* collection = field<void*>(challenge, kChallengeCollection);
    if (!collection || nameIndex >= field<uint32_t>(collection, kCollectionArticles)) return nullptr;
    return game<GetInfoFn>(g_exe->getInfo)(collection, static_cast<uint32_t>(nameIndex));
}

std::string Session::name(void* i) {
    const char* s = i ? game<IdStringFn>(g_exe->idString)(&field<uint32_t>(i, kInfoId)) : nullptr;
    return s ? s : "";
}

uint32_t Session::type(void* i) { return field<uint32_t>(i, kInfoType); }

uint32_t Session::blockCount() { return field<uint32_t>(challenge, kChallengeBlocks); }

std::vector<Block> Session::blocks() {
    std::vector<Block> out;
    const uint32_t n = field<uint32_t>(challenge, kChallengeBlocks);
    void** list = field<void**>(challenge, kChallengeBlocks + 4);
    for (uint32_t i = 0; i < n; i++) {
        void* b = list[i];
        void* bi = b ? field<void*>(b, kBlockInfo) : nullptr;
        if (!bi || !placeable(type(bi)) || (field<uint32_t>(b, kBlockFlags) & kFlagPillar)) continue;
        out.push_back({b, bi, field<void*>(b, kBlockSkin), field<Coord>(b, kBlockCoord), field<uint32_t>(b, kBlockDir) & 3, field<uint32_t>(b, kBlockFlags)});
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

void* Session::blockAt(Coord c) { return valid(c) ? game<GetBlockFn>(g_exe->getBlock)(challenge, c) : nullptr; }

bool Session::place(void* i, void* skin, Coord c, uint32_t d) {
    if (!valid(c)) return false;
    FastStringInt why = {0, *game<wchar_t**>(g_exe->emptyChars)};
    const int can = method<CanPlaceFn>(editor, kSlotCanPlace)(editor, i, c, d, &why);
    game<StringFreeFn>(g_exe->stringFree)(&why);
    if (!can) return false;
    return method<PlaceFn>(editor, kSlotPlace)(editor, i, skin, c, d, 0, 0) != nullptr;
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

bool Session::remove(void* node) { return method<RemoveFn>(editor, kSlotRemove)(editor, node, 1) != 0; }

void Session::keep(void* skin) { if (skin) field<uint32_t>(skin, 4)++; } // CMwNod::MwAddRef

void Session::finish() {
    game<AppFn>(g_exe->autoSave)(app);
    method<AppFn>(editor, kSlotModified)(editor);
    method<AppFn>(app, kSlotShowBlocks)(app);
}

Result run(void* app, Action action, void* user) {
    __try { return runInside(app, action, user); } __except (EXCEPTION_EXECUTE_HANDLER) { return Result::Failed; }
}
Result undo(void* app) {
    __try { return press(app, g_exe ? g_exe->undo : 0); } __except (EXCEPTION_EXECUTE_HANDLER) { return Result::Failed; }
}
Result redo(void* app) {
    __try { return press(app, g_exe ? g_exe->redo : 0); } __except (EXCEPTION_EXECUTE_HANDLER) { return Result::Failed; }
}
bool outline(void* app, const Cells* cells) {
    __try { return showFrame(app, cells); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
Coord mapSize(void* app) {
    __try {
        Session* s = &g_look;
        return look(app, s) == Result::Ok ? s->size : Coord{0, 0, 0};
    } __except (EXCEPTION_EXECUTE_HANDLER) { return {0, 0, 0}; }
}

} // namespace editor

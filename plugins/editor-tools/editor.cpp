// How the game itself does it (CTrackManiaEditorFree::TreatInput 0x477a50, a click with a block and with the eraser):
//   place:  CanPlaceBlock, PlaceBlockSimple at the cursor, then CTrackMania::AutoSave
//   remove: GetBlockFromPlayField, RemoveBlock, then AutoSave and PlayfieldModified
// AutoSave stores the whole map as one undo step, so many blocks followed by one AutoSave are one step.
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
    uintptr_t autoSave;         // CTrackMania::AutoSave()
    uintptr_t isValidCoord;     // CGameCtnChallenge::IsValidCoord(GmNat3)
    uintptr_t getBlock;         // CGameCtnChallenge::GetBlockFromPlayField(GmNat3)
    uintptr_t placeBlockSimple; // CTrackManiaEditor::PlaceBlockSimple(GmNat3, ECardinalDir)
    uintptr_t removeBlock;      // CTrackManiaEditor::RemoveBlock(CGameCtnBlock*, int)
    uintptr_t isOnGround;       // CGameCtnChallenge::IsBlockOnGround(info, GmNat3, ECardinalDir)
    uintptr_t unitCount;        // CGameCtnBlockInfo::GetNbBlockUnitInfos(ground)
    uintptr_t unitOffset;       // CGameCtnBlockInfo::GetRotatedOffset(unit, ECardinalDir, ground)
    uintptr_t stringFree;       // destructor of a wide string
    uintptr_t emptyChars;       // CFastStringBase<wchar_t>::s_EmptyChars
    uint32_t autoSaveHandler, removeHandler; // the address both functions push first
};
constexpr Exe kExes[] = {
    // TMNF 2.11.26 and TMLoader 2.12.0
    {0x4d431494, 0xb3cd94, 0xb38734, 0x4bc7a0, 0x5aae30, 0x5ab210, 0x4aaa70, 0x4acb80, 0x5ad0a0, 0x6618e0, 0x661b30, 0x5f4320, 0xbbf7dc,
     0xa8c55e, 0xa8ba26},
    // TMUF 2.11.26
    {0x4b9e8add, 0xb3cd8c, 0xb3872c, 0x4bc420, 0x5aaf80, 0x5ab3a0, 0x4aa800, 0x4ac910, 0x5ad230, 0x661810, 0x661a60, 0x4f1030, 0xbbf7bc,
     0xa8bf5e, 0xa8b426},
};

// slots of the editor's vtable
constexpr size_t kSlotModified = 0xb4 / 4;  // PlayfieldModified()
constexpr size_t kSlotCanPlace = 0xe8 / 4;  // CanPlaceBlock(info, GmNat3, dir, CFastStringInt&)
constexpr size_t kSlotPlace = 0x108 / 4;    // PlaceBlockSimple
constexpr size_t kSlotRemove = 0x114 / 4;   // RemoveBlock

// members
constexpr size_t kAppEditor = 0x414;
constexpr size_t kEditorChallenge = 0x20;
constexpr size_t kEditorCursor = 0xbc;
constexpr size_t kEditorBlocked = 0x47c; // not 0: ButtonUndoOnClick only shows a hint
constexpr size_t kChallengeBlockInfo = 0x94;
constexpr size_t kCursorCoord = 0x14;
constexpr size_t kCursorDir = 0x3c;
constexpr size_t kBlockFlags = 0x60;
constexpr uint32_t kFlagPillar = 0x4000; // RemoveBlock takes the block on top instead

struct FastStringInt { uint32_t length; wchar_t* chars; };

using AutoSaveFn = void(__thiscall*)(void* app);
using IsValidCoordFn = int(__thiscall*)(void* challenge, Coord at);
using GetBlockFn = void*(__thiscall*)(void* challenge, Coord at);
using IsOnGroundFn = int(__thiscall*)(void* challenge, void* info, Coord at, uint32_t dir);
using UnitCountFn = uint32_t(__thiscall*)(void* info, int ground);
using UnitOffsetFn = Coord*(__thiscall*)(void* info, Coord* out, uint32_t unit, uint32_t dir, int ground);
using CanPlaceFn = int(__thiscall*)(void* editor, void* info, Coord at, uint32_t dir, FastStringInt* why);
using PlaceFn = void(__thiscall*)(void* editor, Coord at, uint32_t dir);
using RemoveFn = int(__thiscall*)(void* editor, void* block, int flag);
using ModifiedFn = void(__thiscall*)(void* editor);
using StringFreeFn = void(__thiscall*)(FastStringInt* s);

uintptr_t g_base = 0;        // where the exe really is (TMLoader's moves)
const Exe* g_exe = nullptr; // nullptr = not usable

uintptr_t at(uintptr_t link) { return g_base + (link - kLinkBase); }
template <class T> T& field(void* p, size_t off) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(p) + off); }
template <class T> T method(void* obj, size_t slot) { return reinterpret_cast<T>((*reinterpret_cast<uintptr_t**>(obj))[slot]); }

struct View { void* editor; void* challenge; void* cursor; Coord at; uint32_t dir; };

Result look(void* app, View* v) {
    if (!g_exe) return Result::WrongExe;
    if (!app) return Result::NotInEditor;
    void* ed = field<void*>(app, kAppEditor);
    if (!ed) return Result::NotInEditor;
    const uintptr_t vtable = field<uintptr_t>(ed, 0);
    if (vtable != at(g_exe->freeEditorVtable) && vtable != at(g_exe->catalogEditorVtable)) return Result::NotInEditor;
    if (field<int>(ed, kEditorBlocked)) return Result::Busy;
    v->editor = ed;
    v->challenge = field<void*>(ed, kEditorChallenge);
    v->cursor = field<void*>(ed, kEditorCursor);
    if (!v->challenge || !v->cursor) return Result::NotInEditor;
    v->at = field<Coord>(v->cursor, kCursorCoord);
    v->dir = field<uint32_t>(v->cursor, kCursorDir);
    return v->dir < 4 ? Result::Ok : Result::Failed;
}

bool valid(const View& v, Coord c) { return reinterpret_cast<IsValidCoordFn>(at(g_exe->isValidCoord))(v.challenge, c) != 0; }

// Where the block's cells are when it stands at origin (the game's own rotation).
void unitsAt(const View& v, void* info, Coord origin, std::vector<Coord>& out) {
    const int ground = reinterpret_cast<IsOnGroundFn>(at(g_exe->isOnGround))(v.challenge, info, origin, v.dir);
    const uint32_t n = reinterpret_cast<UnitCountFn>(at(g_exe->unitCount))(info, ground);
    for (uint32_t i = 0; i < n; i++) {
        Coord o = {};
        reinterpret_cast<UnitOffsetFn>(at(g_exe->unitOffset))(info, &o, i, v.dir, ground);
        out.push_back({origin.x + o.x, origin.y + o.y, origin.z + o.z});
    }
}

bool placeAt(const View& v, void* info, Coord c) {
    if (!valid(v, c)) return false;
    FastStringInt why = {0, *reinterpret_cast<wchar_t**>(at(g_exe->emptyChars))};
    const int can = method<CanPlaceFn>(v.editor, kSlotCanPlace)(v.editor, info, c, v.dir, &why);
    reinterpret_cast<StringFreeFn>(at(g_exe->stringFree))(&why);
    if (!can) return false;
    method<PlaceFn>(v.editor, kSlotPlace)(v.editor, c, v.dir);
    return true;
}

void undoStep(void* app, const View& v) {
    reinterpret_cast<AutoSaveFn>(at(g_exe->autoSave))(app);
    method<ModifiedFn>(v.editor, kSlotModified)(v.editor);
}

Result fillArea(void* app, const Box& box, int* placed) {
    View v;
    const Result r = look(app, &v);
    if (r != Result::Ok) return r;
    void* info = field<void*>(v.challenge, kChallengeBlockInfo);
    if (!info) return Result::NoBlockChosen;
    if (!valid(v, box.lo) || !valid(v, box.hi)) return Result::OutsideMap;
    if (box.cells() > kMaxCells) return Result::TooLarge;
    *placed = fillBox(
        box, [&](Coord c, std::vector<Coord>& out) { unitsAt(v, info, c, out); }, [&](Coord c) { return placeAt(v, info, c); });
    if (!*placed) return Result::CantPlace;
    undoStep(app, v);
    return Result::Ok;
}

Result clearArea(void* app, const Box& box, int* removed) {
    View v;
    const Result r = look(app, &v);
    if (r != Result::Ok) return r;
    if (!valid(v, box.lo) || !valid(v, box.hi)) return Result::OutsideMap;
    if (box.cells() > kMaxCells) return Result::TooLarge;
    // Each cell is asked again: removing one block can take others with it.
    forEach(box, [&](Coord c) {
        void* block = reinterpret_cast<GetBlockFn>(at(g_exe->getBlock))(v.challenge, c);
        if (!block || (field<uint32_t>(block, kBlockFlags) & kFlagPillar)) return;
        if (method<RemoveFn>(v.editor, kSlotRemove)(v.editor, block, 1)) ++*removed;
    });
    if (!*removed) return Result::NothingThere;
    undoStep(app, v);
    return Result::Ok;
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
           startsWith(e.isValidCoord, {0x8b, 0x44, 0x24, 0x04, 0x3b, 0x81, 0xa8, 0x00}) &&
           startsWith(e.getBlock, {0x53, 0x8b, 0x5c, 0x24, 0x10, 0x55, 0x56, 0x8b}) &&
           startsWith(e.placeBlockSimple, {0x53, 0x8b, 0x5c, 0x24, 0x0c, 0x55, 0x8b, 0x6c}) &&
           startsWith(e.isOnGround, {0x83, 0xec, 0x20, 0x53, 0x8b, 0x5c, 0x24, 0x28}) &&
           startsWith(e.unitCount, {0x83, 0x7c, 0x24, 0x04, 0x00, 0x74, 0x0e, 0x81}) &&
           startsWith(e.unitOffset, {0x8b, 0x44, 0x24, 0x08, 0x83, 0xec, 0x0c, 0x53}) &&
           startsWith(e.stringFree, {0x56, 0x8b, 0xf1, 0x8b, 0x46, 0x04, 0x3b, 0x05});
}

} // namespace

const char* text(Result r) {
    switch (r) {
    case Result::Ok: return "Done";
    case Result::WrongExe: return "Not supported in this game";
    case Result::NotInEditor: return "Open the track editor first";
    case Result::Busy: return "Leave the current editor mode first";
    case Result::NoBlockChosen: return "Choose a block first";
    case Result::OutsideMap: return "The area is outside the map";
    case Result::TooLarge: return "The area is too large";
    case Result::CantPlace: return "No room here";
    case Result::NothingThere: return "Nothing to remove here";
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

Result cursor(void* app, Coord* where, uint32_t* dir) {
    __try {
        View v;
        const Result r = look(app, &v);
        if (r == Result::Ok) { *where = v.at; *dir = v.dir; }
        return r;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return Result::Failed; }
}

// After an exception in the game's code the map may be half changed: the caller stops for the session.
Result fill(void* app, const Box& box, int* placed) {
    *placed = 0;
    __try { return fillArea(app, box, placed); } __except (EXCEPTION_EXECUTE_HANDLER) { return Result::Failed; }
}

Result clear(void* app, const Box& box, int* removed) {
    *removed = 0;
    __try { return clearArea(app, box, removed); } __except (EXCEPTION_EXECUTE_HANDLER) { return Result::Failed; }
}

} // namespace editor

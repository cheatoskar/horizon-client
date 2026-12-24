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
constexpr uint32_t kTimestamp = 0x4d431494;

constexpr uintptr_t kFreeEditorVtable = 0xb3cd94; // CTrackManiaEditorFree
constexpr uintptr_t kAutoSave = 0x4bc7a0;         // CTrackMania::AutoSave()
constexpr uintptr_t kIsValidCoord = 0x5aae30;     // CGameCtnChallenge::IsValidCoord(GmNat3)
constexpr uintptr_t kGetBlock = 0x5ab210;         // CGameCtnChallenge::GetBlockFromPlayField(GmNat3)
constexpr uintptr_t kPlaceBlockSimple = 0x4aaa70; // CTrackManiaEditor::PlaceBlockSimple(GmNat3, ECardinalDir)
constexpr uintptr_t kRemoveBlock = 0x4acb80;      // CTrackManiaEditor::RemoveBlock(CGameCtnBlock*, int)
constexpr uintptr_t kIsOnGround = 0x5ad0a0;       // CGameCtnChallenge::IsBlockOnGround(info, GmNat3, ECardinalDir)
constexpr uintptr_t kUnitCount = 0x6618e0;        // CGameCtnBlockInfo::GetNbBlockUnitInfos(ground)
constexpr uintptr_t kUnitOffset = 0x661b30;       // CGameCtnBlockInfo::GetRotatedOffset(unit, ECardinalDir, ground)
constexpr uintptr_t kEmptyChars = 0xbbf7dc;       // CFastStringBase<wchar_t>::s_EmptyChars
constexpr uintptr_t kStringFree = 0x5f4320;       // destructor of a wide string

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

uintptr_t g_base = 0; // 0 = not usable

uintptr_t at(uintptr_t link) { return g_base + (link - kLinkBase); }
template <class T> T& field(void* p, size_t off) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(p) + off); }
template <class T> T method(void* obj, size_t slot) { return reinterpret_cast<T>((*reinterpret_cast<uintptr_t**>(obj))[slot]); }

struct View { void* editor; void* challenge; void* cursor; Coord at; uint32_t dir; };

Result look(void* app, View* v) {
    if (!g_base) return Result::WrongExe;
    if (!app) return Result::NotInEditor;
    void* ed = field<void*>(app, kAppEditor);
    if (!ed || field<uintptr_t>(ed, 0) != at(kFreeEditorVtable)) return Result::NotInEditor;
    if (field<int>(ed, kEditorBlocked)) return Result::Busy;
    v->editor = ed;
    v->challenge = field<void*>(ed, kEditorChallenge);
    v->cursor = field<void*>(ed, kEditorCursor);
    if (!v->challenge || !v->cursor) return Result::NotInEditor;
    v->at = field<Coord>(v->cursor, kCursorCoord);
    v->dir = field<uint32_t>(v->cursor, kCursorDir);
    return v->dir < 4 ? Result::Ok : Result::Failed;
}

bool valid(const View& v, Coord c) { return reinterpret_cast<IsValidCoordFn>(at(kIsValidCoord))(v.challenge, c) != 0; }

// Where the block's cells are when it stands at origin (the game's own rotation).
void unitsAt(const View& v, void* info, Coord origin, std::vector<Coord>& out) {
    const int ground = reinterpret_cast<IsOnGroundFn>(at(kIsOnGround))(v.challenge, info, origin, v.dir);
    const uint32_t n = reinterpret_cast<UnitCountFn>(at(kUnitCount))(info, ground);
    for (uint32_t i = 0; i < n; i++) {
        Coord o = {};
        reinterpret_cast<UnitOffsetFn>(at(kUnitOffset))(info, &o, i, v.dir, ground);
        out.push_back({origin.x + o.x, origin.y + o.y, origin.z + o.z});
    }
}

bool placeAt(const View& v, void* info, Coord c) {
    if (!valid(v, c)) return false;
    FastStringInt why = {0, *reinterpret_cast<wchar_t**>(at(kEmptyChars))};
    const int can = method<CanPlaceFn>(v.editor, kSlotCanPlace)(v.editor, info, c, v.dir, &why);
    reinterpret_cast<StringFreeFn>(at(kStringFree))(&why);
    if (!can) return false;
    method<PlaceFn>(v.editor, kSlotPlace)(v.editor, c, v.dir);
    return true;
}

void undoStep(void* app, const View& v) {
    reinterpret_cast<AutoSaveFn>(at(kAutoSave))(app);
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
        void* block = reinterpret_cast<GetBlockFn>(at(kGetBlock))(v.challenge, c);
        if (!block || (field<uint32_t>(block, kBlockFlags) & kFlagPillar)) return;
        if (method<RemoveFn>(v.editor, kSlotRemove)(v.editor, block, 1)) ++*removed;
    });
    if (!*removed) return Result::NothingThere;
    undoStep(app, v);
    return Result::Ok;
}

struct Site { uintptr_t link; uint8_t bytes[8]; };
constexpr Site kSites[] = {
    {kAutoSave, {0x6a, 0xff, 0x68, 0x5e, 0xc5, 0xa8, 0x00, 0x64}},
    {kIsValidCoord, {0x8b, 0x44, 0x24, 0x04, 0x3b, 0x81, 0xa8, 0x00}},
    {kGetBlock, {0x53, 0x8b, 0x5c, 0x24, 0x10, 0x55, 0x56, 0x8b}},
    {kPlaceBlockSimple, {0x53, 0x8b, 0x5c, 0x24, 0x0c, 0x55, 0x8b, 0x6c}},
    {kRemoveBlock, {0x6a, 0xff, 0x68, 0x26, 0xba, 0xa8, 0x00, 0x64}},
    {kIsOnGround, {0x83, 0xec, 0x20, 0x53, 0x8b, 0x5c, 0x24, 0x28}},
    {kUnitCount, {0x83, 0x7c, 0x24, 0x04, 0x00, 0x74, 0x0e, 0x81}},
    {kUnitOffset, {0x8b, 0x44, 0x24, 0x08, 0x83, 0xec, 0x0c, 0x53}},
    {kStringFree, {0x56, 0x8b, 0xf1, 0x8b, 0x46, 0x04, 0x3b, 0x05}},
};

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
    g_base = 0;
    if (!exeBase || exeTimestamp != kTimestamp || exeBase != kLinkBase) return false; // the exe has no relocations
    __try {
        for (const Site& s : kSites)
            if (memcmp(reinterpret_cast<const void*>(s.link), s.bytes, sizeof(s.bytes)) != 0) return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    g_base = exeBase;
    return true;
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

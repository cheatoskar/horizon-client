// The map editor of TMNF 2.11.26 (exe timestamp 0x4d431494), as far as this plugin needs it.
// Addresses are link addresses (image base 0x400000). Read from the exe itself, nothing taken from other mods.
#pragma once
#include <stdint.h>

namespace editor {

struct Coord { uint32_t x, y, z; }; // GmNat3, in blocks

enum class Result {
    Ok,
    WrongExe,      // not the exe the addresses belong to, or another mod changed these functions
    NotInEditor,   // no free map editor open
    Busy,          // the editor is in a mode where its own Undo button is blocked too
    NoBlockChosen,
    OutsideMap,
    CantPlace,     // the game's own check said no for every block
    NothingThere,
    Failed,        // the game's code raised an exception
};

const char* text(Result r);

// Once at start: compares the first bytes of every function that gets called.
bool init(uintptr_t exeBase, uint32_t exeTimestamp);

// Where the editor's cursor is. app = the game's CTrackMania object.
Result cursor(void* app, Coord* at, uint32_t* dir);

// count blocks from the cursor along x, the chosen block, the cursor's direction. One undo step.
Result place(void* app, int count, int* placed);

// The same places, emptied. One undo step.
Result remove(void* app, int count, int* removed);

} // namespace editor

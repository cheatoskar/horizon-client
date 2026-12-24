// The map editor of TMNF 2.11.26 (exe timestamp 0x4d431494), as far as this plugin needs it.
// Addresses are link addresses (image base 0x400000). Read from the exe itself, nothing taken from other mods.
#pragma once
#include <stdint.h>

#include "area.h"

namespace editor {

enum class Result {
    Ok,
    WrongExe,      // not the exe the addresses belong to, or another mod changed these functions
    NotInEditor,   // no free map editor open
    Busy,          // the editor is in a mode where its own Undo button is blocked too
    NoBlockChosen,
    OutsideMap,
    TooLarge,      // more than kMaxCells
    CantPlace,     // the game's own check said no for every block
    NothingThere,
    Failed,        // the game's code raised an exception
};

const char* text(Result r);

// Once at start: compares the first bytes of every function that gets called.
bool init(uintptr_t exeBase, uint32_t exeTimestamp);

// Where the editor's cursor is. app = the game's CTrackMania object.
Result cursor(void* app, Coord* at, uint32_t* dir);

// Fills the area with the chosen block in the cursor's direction. One undo step.
Result fill(void* app, const Box& box, int* placed);

// Removes the blocks in the area. One undo step. Pillars go with the block they carry, so nothing outside the area falls.
Result clear(void* app, const Box& box, int* removed);

} // namespace editor

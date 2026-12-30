// The map editor of TMNF, TMUF, Nations ESWC, Sunrise and Original, as far as this plugin needs it.
// Everything here is read from the exes themselves, nothing taken from other mods.
#pragma once
#include <stdint.h>

#include <string>
#include <vector>

#include "area.h"

namespace editor {

enum class Result {
    Ok,
    WrongExe,    // not an exe the addresses belong to, or another mod changed these functions
    NotInEditor, // no free map editor open
    Busy,        // the editor is in a mode where its own Undo button is blocked too
    Failed,      // the game's code raised an exception
};
const char* text(Result r);
// Where the game's code raised the exception behind Result::Failed, for the log. "" without one.
std::string lastFault();
bool rendererFound(); // at the last action: the switch that keeps the game from uploading half-built models

// Once at start: compares the first bytes of every function that gets called.
bool init(uintptr_t exeBase, uint32_t exeTimestamp);

// CGameCtnBlockInfo's kinds. Terrain, clips and pillars come and go by themselves.
enum : uint32_t { kFlat = 0, kFrontier = 1, kClassic = 2, kRoad = 3, kClip = 4, kSlope = 5, kPylon = 6, kRectAsym = 7 };
inline bool placeable(uint32_t type) { return type == kClassic || type == kRoad || type == kSlope || type == kRectAsym; }

struct Block {
    void* node;
    void* info;
    void* skin;
    Coord at;
    uint32_t dir, flags;
};

// A block that is only shown, not placed.
struct Model {
    void* info;
    Coord at;
    uint32_t dir, variant;
};

// The open map while one action runs (see run). Game thread.
class Session {
public:
    Coord size, cursor;  // the map's, in blocks; the editor's cursor
    uint32_t dir;        // the cursor's direction
    void* chosen;        // block info picked in the editor, may be null
    bool bare, held;     // the cursor shows no block; bareCursor keeps the chosen one

    std::vector<std::string> names();          // every block of this environment
    void* info(size_t nameIndex);              // loads it when needed, may be null
    std::string name(void* info);
    uint32_t type(void* info);
    uint32_t blockCount();                     // all of them, terrain included
    void* newest();                            // the block placed last, whatever it is; null without blocks
    // What the player placed after "since" (the newest then). False: nothing, or not to tell.
    bool placedAfter(void* since, Block* out);
    std::vector<Block> blocks();               // what the player placed: no terrain, clips or pillars
    // The cells a block takes at origin (the game's own rotation).
    void units(void* info, Coord origin, uint32_t dir, std::vector<Coord>* out);
    // The player's block under the mouse, wherever it stands. False: the mouse is on terrain, a pillar or the sky.
    bool underMouse(Block* out);
    void* blockAt(Coord c);                    // the block the game keeps for this cell, terrain included
    // Like a click in the editor: only where the game allows it, roads join, pillars come by themselves.
    bool place(void* info, void* skin, Coord at, uint32_t dir);
    bool fits(void* info, Coord at, uint32_t dir); // what place asks first
    std::string why;                           // what the game said when it refused, in the player's language
    // Without the game's check, into other blocks too: they stay. flags = Block::flags of the original, or 0.
    bool placeInto(void* info, void* skin, Coord at, uint32_t dir, uint32_t flags);
    // Joins two roads next to each other, as drawing from one to the other does. False: nothing changed.
    bool join(Coord a, Coord b);
    bool remove(void* node);
    void drop(void* skin); // gives back what keep took
    void keep(void* skin);                     // a skin on the clipboard outlives its block (never released: a few bytes)
    void finish();                             // one undo step, new blocks appear
    // Hangs the models of these blocks into the map, instead of the ones before. outline(..., true) shows them.
    void show(const std::vector<Model>& models);

    void* app; void* editor; void* challenge;
private:
    bool valid(Coord c);
    int ground(void* info, Coord at, uint32_t dir);
};

using Action = void (*)(Session& s, void* user);
// Runs action on the open map. After Failed the map may be half changed: the caller stops for the session.
Result run(void* app, Action action, void* user);

// The editor's own buttons.
Result undo(void* app);
Result redo(void* app);

// Takes the chosen block off the cursor (Session::chosen still names it) or gives it back.
Result bareCursor(void* app, bool on);
void newMap(); // forgets the block it keeps

// Shows the game's frame around the cells, null hides it. False: not possible (only the frame is missing then).
enum class Colour { Blue, Green, Yellow, Red };
// models: the ones of Session::show stay, otherwise they go.
bool outline(void* app, const Cells* cells, Colour colour = Colour::Blue, bool models = false);
Coord mapSize(void* app); // 0,0,0 without an open editor

} // namespace editor

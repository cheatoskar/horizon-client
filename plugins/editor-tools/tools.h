// What the window, the hotkeys and the command line do. Game thread only.
#pragma once
#include <string>
#include <vector>

#include "editor.h"

namespace tools {

enum class Occupied { Keep, Replace, Overlap }; // cells that already have a block

struct Reply {
    bool ok;
    std::string text;
};

struct State {
    editor::Coord pos[2];
    bool set[2];
    Occupied occupied;
    bool broken; // the game's code raised an exception: nothing more until a restart
};
State& state();

// "//set 70%RoadMain,30%air" and so on, with or without the slashes.
Reply command(void* app, const std::string& line);
const std::vector<std::string>& helpLines();
// Block names of the open map's environment, read at the first command. For completion.
const std::vector<std::string>& knownNames();

// What the sheet shows, read every frame.
struct Info {
    bool open, ready;     // the map editor is open; it takes commands now
    std::string block;    // chosen in the editor, "" = none
    bool blockFits;       // not terrain
    std::string area;     // "11 x 6 x 5 cells, 14 blocks"
    size_t blocks;        // in the selection
    size_t copied;
};
Info info(void* app);

void newMap();            // another map or none: positions belong to the old one
void showSelection(void* app, bool on);

} // namespace tools

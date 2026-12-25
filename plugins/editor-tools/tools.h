// What the window, the hotkeys and the command line do. Game thread only.
#pragma once
#include <string>
#include <vector>

#include "complete.h"
#include "editor.h"

namespace tools {

// What a click on the map does while the tools have the mouse.
enum class Mouse { Editor, First, Second, Paste };
enum class Occupied { Keep, Replace, Overlap }; // cells that already have a block

struct Reply {
    bool ok;
    std::string text;
};

struct State {
    editor::Coord pos[2];
    bool set[2];
    Occupied occupied;
    Mouse mouse;
    bool broken; // the game's code raised an exception: nothing more until a restart
};
State& state();

// "//set 70%RoadMain,30%air" and so on, with or without the slashes.
Reply command(void* app, const std::string& line);
const std::vector<editor::CommandInfo>& commandList();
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
    std::string last;     // where the player placed the last block, "" = none yet
    size_t fit, replace, out; // while pasting: blocks that go in, those of them that take the place of others, left out
    bool moved;           // the cursor went on while the mouse is taken: the frame has to follow (showSelection)
};
Info info(void* app);

void mouse(void* app, Mouse to); // takes the mouse for marking or pasting, or gives it back
// The left button on the map. Down sets a corner or the copy, a drag ends in the other corner.
Reply click(void* app, bool down);

void newMap();            // another map or none: positions belong to the old one
void showSelection(void* app, bool on);

} // namespace tools

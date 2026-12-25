// The tool sheet at the left edge of the map editor: symbols, the chosen block, the command line. Only Dear ImGui here,
// so tests\sheet_preview.cpp can draw it without the game. The symbols are the ones of my OpenTMF editor.
#pragma once
#include <string>
#include <vector>

#include "complete.h"
#include "imgui.h"

namespace sheet {

enum KeyId { kPos1, kPos2, kFill, kClear, kUndo, kRedo, kCut, kCopy, kPaste, kMark, kLine, kShow, kKeyCount };

struct View {
    bool ready;           // the editor takes commands now
    bool set[2];
    std::string pos[2];
    std::string area;     // "11 x 6 x 5 cells, 14 blocks"
    bool hasBlocks;       // in the selection
    std::string block;    // chosen in the editor, "" = none
    bool blockFits;       // not terrain
    size_t copied;        // blocks on the clipboard
    std::string last;     // where the last block was placed, "" = none yet
    int mouse;            // a click on the map: 0 the editor's, 1 first corner, 2 other corner, 3 sets the copy
    size_t fit, replace, out; // of the copy at the cursor, with mouse 3
    int occupied;         // 0 keep, 1 replace, 2 overlap
    const char* keys[kKeyCount];
    const std::vector<std::string>* names;           // for the suggestions
    const std::vector<editor::CommandInfo>* actions;
    ImFont* text;
    ImFont* small;
    float scale;
};

// Draws it. What was clicked or typed comes back as commands ("copy", "//set hand", "mode", "mark", "hang").
void draw(const View& v, std::vector<std::string>* commands);

void note(bool ok, const std::string& text); // an answer for the lines above the command line
void typeCommand();                          // the command line gets the keyboard
bool toggle();                               // folded to a small tab and back; true: open now
void unfold();

} // namespace sheet

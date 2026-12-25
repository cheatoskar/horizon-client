// Suggestions of the command line: which commands, block names or directions fit what is typed so far. No game, no ImGui.
#pragma once
#include <string>
#include <vector>

namespace editor {

struct CommandInfo {
    const char* name; // without the slashes
    const char* args; // "<block> <radius>": the words decide what is suggested
    const char* what;
};

struct Suggestion {
    std::string text; // goes into the line
    std::string what; // shown behind it, may be ""
};

struct Suggestions {
    size_t from = 0, to = 0;       // the part of the line a suggestion replaces
    std::vector<Suggestion> list;  // best first
    bool more = false;             // the command expects something after this word
    const CommandInfo* command = nullptr; // known once the name is complete
};

Suggestions suggest(const std::string& line, size_t cursor, const std::vector<CommandInfo>& commands, const std::vector<std::string>& blocks);

} // namespace editor

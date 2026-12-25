#include "complete.h"

#include <string.h>

#include "area.h"

namespace editor {
namespace {
std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return s;
}
bool starts(const std::string& text, const std::string& word) { return lower(text).compare(0, word.size(), lower(word)) == 0; }

// "<block> <radius> [height]": the word at this place, without the brackets
std::string argument(const char* args, size_t at) {
    std::string word;
    size_t n = 0;
    for (const char* p = args; ; p++) {
        if (*p && *p != ' ') { if (!strchr("<>[]", *p)) word += *p; continue; }
        if (!word.empty() && n++ == at) return word;
        word.clear();
        if (!*p) return "";
    }
}
} // namespace

Suggestions suggest(const std::string& line, size_t cursor, const std::vector<CommandInfo>& commands, const std::vector<std::string>& blocks) {
    Suggestions s;
    if (cursor > line.size()) cursor = line.size();
    s.to = cursor;
    size_t start = 0;
    while (start < line.size() && (line[start] == '/' || line[start] == ' ')) start++;
    const size_t end = line.find(' ', start);
    if (cursor <= start || end == std::string::npos || cursor <= end) { // the command itself
        const std::string word = cursor > start ? line.substr(start, cursor - start) : "";
        for (int pass = 0; pass < 2; pass++) // what starts with it first, then what has it inside
            for (const CommandInfo& c : commands)
                if (starts(c.name, word) ? pass == 0 : pass == 1 && contains(c.name, word))
                    s.list.push_back({std::string("//") + c.name, (*c.args ? std::string(c.args) + "  " : std::string()) + c.what});
        for (const CommandInfo& c : commands)
            if (lower(word) == c.name) s.command = &c;
        s.more = s.command ? *s.command->args != 0 : s.list.size() == 1 && strchr(s.list[0].what.c_str(), ' ') && strchr("<[", s.list[0].what[0]);
        return s;
    }
    const std::string name = lower(line.substr(start, end - start));
    for (const CommandInfo& c : commands)
        if (name == c.name) s.command = &c;
    if (!s.command) return s;
    size_t index = 0, from = end;
    for (size_t i = end; i < cursor; i++)
        if (line[i] == ' ') {
            if (i > end && line[i - 1] != ' ') index++;
            from = i + 1;
        }
    const std::string kind = argument(s.command->args, index);
    if (kind == "block" || kind == "old" || kind == "new") {
        for (size_t i = from; i < cursor; i++)
            if (line[i] == ',' || line[i] == '%') from = i + 1; // a mix: 70%RoadMain,30%air
        const std::string word = line.substr(from, cursor - from);
        if (starts("hand", word)) s.list.push_back({"hand", "the chosen block"});
        if (starts("air", word)) s.list.push_back({"air", "nothing"});
        for (int pass = 0; pass < 2; pass++)
            for (const std::string& b : blocks) {
                if (b.empty()) continue;
                const bool first = starts(b, word) || starts(b, "Stadium" + word);
                if (first ? pass == 0 : pass == 1 && contains(b, word)) s.list.push_back({b, ""});
            }
    } else if (kind == "last") {
        if (starts("last", line.substr(from, cursor - from))) s.list.push_back({"last", "the block placed last"});
    } else if (kind == "cursor") {
        if (starts("cursor", line.substr(from, cursor - from))) s.list.push_back({"cursor", "not the last block"});
    } else if (kind == "dir" || kind == "n") {
        static const char* const kDirections[][2] = {{"north", ""}, {"east", ""}, {"south", ""}, {"west", ""}, {"up", ""}, {"down", ""}};
        const std::string word = line.substr(from, cursor - from);
        const bool takesDirection = strstr(s.command->args, "dir") != nullptr;
        if (takesDirection)
            for (const auto& d : kDirections)
                if (starts(d[0], word)) s.list.push_back({d[0], ""});
    }
    s.from = from;
    s.more = !argument(s.command->args, index + 1).empty();
    return s;
}

} // namespace editor

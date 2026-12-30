#include "area.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>

namespace editor {
namespace {
std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}
std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
// "n:e" style suffix; false for a letter that is no direction
bool dirLetter(char c, int* out) {
    switch (tolower(static_cast<unsigned char>(c))) {
    case 'n': *out = 0; return true;
    case 'e': *out = 1; return true;
    case 's': *out = 2; return true;
    case 'w': *out = 3; return true;
    case 'r': *out = kRandomDir; return true;
    default: return false;
    }
}
} // namespace

Cells boxCells(Coord mapSize, const Box& b, Shape shape) {
    Cells cells(mapSize);
    for (uint32_t x = b.lo.x; x <= b.hi.x && x < mapSize.x; x++)
        for (uint32_t y = b.lo.y; y <= b.hi.y && y < mapSize.y; y++)
            for (uint32_t z = b.lo.z; z <= b.hi.z && z < mapSize.z; z++) {
                const bool side = x == b.lo.x || x == b.hi.x || z == b.lo.z || z == b.hi.z;
                const bool end = y == b.lo.y || y == b.hi.y;
                if (shape == Shape::Walls && !side) continue;
                if (shape == Shape::Shell && !side && !end) continue;
                cells.add(int(x), int(y), int(z));
            }
    return cells;
}

Cells roundCells(Coord mapSize, Coord c, Shape shape, int radius, int height) {
    Cells cells(mapSize);
    const bool pyramid = shape == Shape::Pyramid || shape == Shape::HollowPyramid;
    const bool cylinder = shape == Shape::Cylinder || shape == Shape::HollowCylinder;
    const int lowest = pyramid || cylinder ? 0 : -radius, highest = pyramid ? radius - 1 : cylinder ? height - 1 : radius;
    const double r2 = (radius + 0.5) * (radius + 0.5);
    auto in = [&](int x, int y, int z) {
        if (y < lowest || y > highest) return false;
        if (pyramid) return abs(x) <= radius - 1 - y && abs(z) <= radius - 1 - y;
        if (cylinder) return double(x) * x + double(z) * z <= r2;
        return double(x) * x + double(y) * y + double(z) * z <= r2;
    };
    for (int x = -radius; x <= radius; x++)
        for (int y = lowest; y <= highest; y++)
            for (int z = -radius; z <= radius; z++) {
                if (!in(x, y, z)) continue;
                const bool sides = in(x - 1, y, z) && in(x + 1, y, z) && in(x, y, z - 1) && in(x, y, z + 1);
                const bool ends = in(x, y - 1, z) && in(x, y + 1, z);
                if (shape == Shape::HollowCylinder && sides) continue; // a tube: open at both ends
                if ((shape == Shape::HollowSphere || shape == Shape::HollowPyramid) && sides && ends) continue;
                cells.add(int(c.x) + x, int(c.y) + y, int(c.z) + z);
            }
    return cells;
}

Cells lineCells(Coord mapSize, Coord a, Coord b) {
    Cells cells(mapSize);
    const int dx = int(b.x) - int(a.x), dy = int(b.y) - int(a.y), dz = int(b.z) - int(a.z);
    const int n = (std::max)({abs(dx), abs(dy), abs(dz), 1});
    for (int i = 0; i <= n; i++)
        cells.add(int(a.x) + int(lround(double(dx) * i / n)), int(a.y) + int(lround(double(dy) * i / n)), int(a.z) + int(lround(double(dz) * i / n)));
    return cells;
}

Offset step(uint32_t dir) {
    switch (dir & 3) {
    case 0: return {0, 0, 1};
    case 1: return {-1, 0, 0};
    case 2: return {0, 0, -1};
    default: return {1, 0, 0};
    }
}

bool parseDirection(const std::string& word, uint32_t cursorDir, Offset* out) {
    const std::string w = lower(word);
    if (w.empty() || w == "me") *out = step(cursorDir);
    else if (w == "n" || w == "north") *out = step(0);
    else if (w == "e" || w == "east") *out = step(1);
    else if (w == "s" || w == "south") *out = step(2);
    else if (w == "w" || w == "west") *out = step(3);
    else if (w == "u" || w == "up") *out = {0, 1, 0};
    else if (w == "d" || w == "down") *out = {0, -1, 0};
    else return false;
    return true;
}

bool parseMix(const std::string& text, std::vector<MixItem>* out, std::string* why) {
    out->clear();
    size_t at = 0;
    while (at <= text.size()) {
        size_t end = text.find(',', at);
        if (end == std::string::npos) end = text.size();
        std::string part = trim(text.substr(at, end - at));
        at = end + 1;
        MixItem item = {1.0, "", kCursorDir};
        const size_t percent = part.find('%');
        if (percent != std::string::npos) {
            char* stop = nullptr;
            const std::string number = part.substr(0, percent);
            item.weight = strtod(number.c_str(), &stop);
            if (number.empty() || *stop || !(item.weight > 0) || item.weight > 1000000) { *why = "Not a percentage: " + number + "%"; return false; }
            part = trim(part.substr(percent + 1));
        }
        const size_t colon = part.rfind(':');
        if (colon != std::string::npos) {
            if (colon + 2 != part.size() || !dirLetter(part[colon + 1], &item.dir)) { *why = "Direction: n, e, s, w or r"; return false; }
            part = trim(part.substr(0, colon));
        }
        if (part.empty()) { *why = "Block name missing"; return false; }
        item.name = part;
        out->push_back(item);
    }
    return true;
}

size_t pick(const std::vector<MixItem>& mix, uint32_t random) {
    double sum = 0;
    for (const MixItem& m : mix) sum += m.weight;
    double at = sum * (random / 4294967296.0);
    for (size_t i = 0; i < mix.size(); i++) {
        if (at < mix[i].weight) return i;
        at -= mix[i].weight;
    }
    return mix.size() - 1;
}

bool contains(const std::string& text, const std::string& word) { return lower(text).find(lower(word)) != std::string::npos; }

int findName(const std::vector<std::string>& names, const std::string& word, std::string* why) {
    const std::string w = lower(word);
    std::vector<int> partly;
    for (size_t i = 0; i < names.size(); i++) {
        const std::string n = lower(names[i]);
        if (n == w) return int(i);
        if (n.find(w) != std::string::npos) partly.push_back(int(i));
    }
    for (int i : partly)
        if (lower(names[size_t(i)]) == "stadium" + w) return i;
    if (partly.size() == 1) return partly[0];
    if (partly.empty()) { *why = "No block named " + word; return -1; }
    *why = std::to_string(partly.size()) + " blocks match " + word + ": ";
    for (size_t i = 0; i < partly.size() && i < 3; i++) *why += (i ? ", " : "") + names[size_t(partly[i])];
    if (partly.size() > 3) *why += ", ...";
    return -1;
}

bool parseCommand(const std::string& line, Command* out) {
    out->name.clear();
    out->args.clear();
    std::vector<std::string> words;
    std::string word;
    for (char c : line + " ") {
        if (c != ' ' && c != '\t') { word += c; continue; }
        if (!word.empty()) words.push_back(word);
        word.clear();
    }
    if (words.empty()) return false;
    const size_t start = words[0].find_first_not_of('/');
    if (start == std::string::npos) return false;
    out->name = lower(words[0].substr(start));
    // "50%A, 50%B": a space after the comma belongs to the mix
    for (size_t i = 1; i < words.size(); i++) {
        if (!out->args.empty() && (out->args.back().back() == ',' || words[i][0] == ',')) out->args.back() += words[i];
        else out->args.push_back(words[i]);
    }
    return true;
}

bool parseInt(const std::string& s, int lo, int hi, int* out) {
    char* stop = nullptr;
    const long v = strtol(s.c_str(), &stop, 10);
    if (s.empty() || *stop || v < lo || v > hi) return false;
    *out = int(v);
    return true;
}

bool parseCoord(const std::string& s, Coord* out) {
    const size_t a = s.find(','), b = a == std::string::npos ? a : s.find(',', a + 1);
    int x = 0, y = 0, z = 0;
    if (b == std::string::npos || !parseInt(s.substr(0, a), 0, 255, &x) || !parseInt(s.substr(a + 1, b - a - 1), 0, 255, &y) || !parseInt(s.substr(b + 1), 0, 255, &z))
        return false;
    *out = {uint32_t(x), uint32_t(y), uint32_t(z)};
    return true;
}

int turnedCorner(int lo, int before, int after, int length) {
    return (std::max)(0, (std::min)(lo + (before - after) / 2, length - after)); // rounds towards 0 both ways
}

// ---- roads
namespace {
constexpr uint32_t kRoadShape[16] = {0, 1, 1, 2, 1, 3, 2, 4, 1, 2, 3, 4, 2, 4, 4, 5};
constexpr uint32_t kRoadDir[16] = {0, 0, 1, 0, 2, 0, 1, 0, 3, 3, 1, 3, 2, 2, 1, 0};
} // namespace

uint32_t roadLinks(uint32_t shape, uint32_t dir) {
    if (!shape) return 0;
    for (uint32_t i = 1; i < 16; i++)
        if (kRoadShape[i] == shape && kRoadDir[i] == (dir & 3)) return i;
    return shape == 3 && dir & 2 ? roadLinks(shape, dir & 1) : shape == 5 ? 15 : 0; // the same road the other way round
}

void roadShape(uint32_t links, uint32_t* shape, uint32_t* dir) {
    *shape = kRoadShape[links & 15];
    *dir = kRoadDir[links & 15];
}

// ---- mirror images
namespace {
// Found by comparing the models of all blocks (my OpenTMF editor does it), one line per block and version. The last
// line only ends the list.
constexpr MirrorPair kPairs[] = {
#include "mirror_pairs.inc"
    {"", false, "", 0},
};
constexpr size_t kPairCount = sizeof(kPairs) / sizeof(kPairs[0]) - 1;
} // namespace

size_t mirrorPairs() { return kPairCount; }

bool mirrorImage(const MirrorPair* pairs, size_t n, const std::string& name, bool ground, uint32_t dir, Across a, std::string* partner, uint32_t* partnerDir) {
    for (size_t i = 0; i < n; i++) {
        if (pairs[i].ground != ground || name != pairs[i].name) continue;
        *partner = pairs[i].partner;
        *partnerDir = (mirrored(dir, a) + pairs[i].dir) & 3;
        return true;
    }
    return false;
}

bool mirrorImage(const std::string& name, bool ground, bool road, uint32_t dir, Across a, std::string* partner, uint32_t* partnerDir) {
    if (!road) return mirrorImage(kPairs, kPairCount, name, ground, dir, a, partner, partnerDir);
    *partner = name;
    *partnerDir = mirrored(dir, a);
    return true;
}

} // namespace editor

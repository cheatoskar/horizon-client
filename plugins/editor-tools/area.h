// Areas, shapes, block mixes and commands of the editor tools. No game code here, so tests\area_test.cpp can check it.
#pragma once
#include <stdint.h>

#include <algorithm>
#include <string>
#include <vector>

namespace editor {

struct Coord { uint32_t x, y, z; }; // GmNat3, in blocks
struct Offset { int x, y, z; };

inline bool same(Coord a, Coord b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

struct Box {
    Coord lo, hi; // both inside
    Box(Coord a, Coord b)
        : lo{(std::min)(a.x, b.x), (std::min)(a.y, b.y), (std::min)(a.z, b.z)}, hi{(std::max)(a.x, b.x), (std::max)(a.y, b.y), (std::max)(a.z, b.z)} {}
    uint64_t cells() const { return (uint64_t(hi.x - lo.x) + 1) * (uint64_t(hi.y - lo.y) + 1) * (uint64_t(hi.z - lo.z) + 1); }
    bool holds(Coord c) const { return c.x >= lo.x && c.x <= hi.x && c.y >= lo.y && c.y <= hi.y && c.z >= lo.z && c.z <= hi.z; }
};

// Which cells of the map belong to something.
class Cells {
public:
    explicit Cells(Coord size) : size_(size), bits_(size_t(size.x) * size.y * size.z) {}
    Coord size() const { return size_; }
    bool inside(int x, int y, int z) const { return x >= 0 && y >= 0 && z >= 0 && uint32_t(x) < size_.x && uint32_t(y) < size_.y && uint32_t(z) < size_.z; }
    bool has(Coord c) const { return c.x < size_.x && c.y < size_.y && c.z < size_.z && bits_[index(c)]; }
    void add(int x, int y, int z) { if (inside(x, y, z)) bits_[index({uint32_t(x), uint32_t(y), uint32_t(z)})] = 1; }
    size_t count() const { return size_t(std::count(bits_.begin(), bits_.end(), uint8_t(1))); }
    // Bottom level first, so upper levels find what they stand on.
    template <class Each> void each(Each f) const {
        for (uint32_t y = 0; y < size_.y; y++)
            for (uint32_t z = 0; z < size_.z; z++)
                for (uint32_t x = 0; x < size_.x; x++)
                    if (bits_[index({x, y, z})]) f(Coord{x, y, z});
    }
private:
    size_t index(Coord c) const { return (size_t(c.x) * size_.y + c.y) * size_.z + c.z; } // the game's own order
    Coord size_;
    std::vector<uint8_t> bits_;
};

enum class Shape { Box, Walls, Shell, Sphere, HollowSphere, Cylinder, HollowCylinder, Pyramid, HollowPyramid };

// Box, Walls (the four sides) and Shell (sides, floor, top) of a selection.
Cells boxCells(Coord mapSize, const Box& b, Shape shape);
// The round shapes: a sphere around c; cylinder and pyramid stand on c's level. height only counts for cylinders.
Cells roundCells(Coord mapSize, Coord c, Shape shape, int radius, int height);
// A line of cells from a to b.
Cells lineCells(Coord mapSize, Coord a, Coord b);

// Directions as in the game: 0 north (+z), 1 east (-x), 2 south (-z), 3 west (+x).
Offset step(uint32_t dir);
// "n", "north", "up", ...; "" = the cursor's direction. False: not a direction.
bool parseDirection(const std::string& word, uint32_t cursorDir, Offset* out);

// ---- block mixes: "Name", "hand", "air", "70%A,30%B", each with an optional ":n/e/s/w/r" (r = random)
struct MixItem {
    double weight;
    std::string name; // as typed; "hand" = the block chosen in the editor, "air" = nothing
    int dir;          // 0..3, kCursorDir, kRandomDir
};
constexpr int kCursorDir = -1, kRandomDir = -2;
bool parseMix(const std::string& text, std::vector<MixItem>* out, std::string* why);
size_t pick(const std::vector<MixItem>& mix, uint32_t random);

// The name a player means: exact, "Stadium" + word, or the only one with the word in it (case does not matter).
// -1 and the reason otherwise.
int findName(const std::vector<std::string>& names, const std::string& word, std::string* why);
bool contains(const std::string& text, const std::string& word); // case does not matter

struct Random {
    uint32_t state;
    uint32_t next() { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state; }
};

// ---- commands
struct Command {
    std::string name;              // lower case, without the slashes
    std::vector<std::string> args;
};
bool parseCommand(const std::string& line, Command* out);
bool parseInt(const std::string& s, int lo, int hi, int* out);
bool parseCoord(const std::string& s, Coord* out); // "12,1,20"

// ---- clipboard
// Turns cells of a w x d area by 90 degrees clockwise as seen by the game's directions (north to east).
inline Offset turn(Offset c, int d) { return {d - 1 - c.z, c.y, c.x}; }
// Where the lowest corner of an area goes that is turned by quarters around its middle: size before and after along
// one axis, length = the map's. Two quarters end where they began, at the edge of the map it moves inside.
int turnedCorner(int lo, int before, int after, int length);

// ---- roads
// A road has one shape for the neighbours it is joined with: alone, dead end, curve, straight, T, crossing (0 to 5).
// links: bit n = joined towards direction n. The game's own table (CGameCtnUtils::GetRoadJunctions).
uint32_t roadLinks(uint32_t shape, uint32_t dir);
void roadShape(uint32_t links, uint32_t* shape, uint32_t* dir);
inline uint32_t turnedLinks(uint32_t links) { return ((links << 1) | (links >> 3)) & 15; }

// ---- mirror images
enum class Across { X, Z }; // the axis whose ends change places
// The direction that points the mirrored way.
inline uint32_t mirrored(uint32_t dir, Across a) { return ((a == Across::X ? 4u : 6u) - (dir & 3)) & 3; }
inline Offset mirrored(Offset c, int w, int d, Across a) { return a == Across::X ? Offset{w - 1 - c.x, c.y, c.z} : Offset{c.x, c.y, d - 1 - c.z}; }
struct MirrorPair {
    const char* name;
    bool ground;
    const char* partner; // the block that looks like name facing north, seen in a mirror across X
    uint32_t dir;        // and where it faces then
};
// The block that is the mirror image of name at dir. Roads take their shape from their neighbours and are their own.
// False: none is known, better said than guessed.
bool mirrorImage(const std::string& name, bool ground, bool road, uint32_t dir, Across a, std::string* partner, uint32_t* partnerDir);
bool mirrorImage(const MirrorPair* pairs, size_t n, const std::string& name, bool ground, uint32_t dir, Across a, std::string* partner, uint32_t* partnerDir);
inline uint32_t mirroredLinks(uint32_t links, Across a) {
    uint32_t out = 0;
    for (uint32_t d = 0; d < 4; d++)
        if (links >> d & 1) out |= 1u << mirrored(d, a);
    return out;
}
size_t mirrorPairs(); // 0: this build has no list

} // namespace editor

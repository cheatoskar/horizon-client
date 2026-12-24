// The area between two corners and which cells a fill uses. No game code here, so tests\area_test.cpp can check it.
#pragma once
#include <stdint.h>

#include <algorithm>
#include <vector>

namespace editor {

struct Coord { uint32_t x, y, z; }; // GmNat3, in blocks

inline bool same(Coord a, Coord b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

struct Box {
    Coord lo, hi; // both inside
    Box(Coord a, Coord b)
        : lo{(std::min)(a.x, b.x), (std::min)(a.y, b.y), (std::min)(a.z, b.z)}, hi{(std::max)(a.x, b.x), (std::max)(a.y, b.y), (std::max)(a.z, b.z)} {}
    uint64_t cells() const { return (uint64_t(hi.x - lo.x) + 1) * (uint64_t(hi.y - lo.y) + 1) * (uint64_t(hi.z - lo.z) + 1); }
    // A block may be higher than the area, but not wider.
    bool holds(Coord c) const { return c.x >= lo.x && c.x <= hi.x && c.z >= lo.z && c.z <= hi.z && c.y >= lo.y; }
};

constexpr uint64_t kMaxCells = 4096;

// Bottom level first, so upper levels find what they stand on.
template <class Each> void forEach(const Box& b, Each each) {
    for (uint32_t y = b.lo.y; y <= b.hi.y; y++)
        for (uint32_t z = b.lo.z; z <= b.hi.z; z++)
            for (uint32_t x = b.lo.x; x <= b.hi.x; x++) each(Coord{x, y, z});
}

// units(origin, out) lists the cells a block placed at origin takes; place(origin) places it (false: the game said no).
// A block never lands on one placed by the same fill. Returns the number of blocks placed.
template <class Units, class Place> int fillBox(const Box& b, Units units, Place place) {
    std::vector<Coord> taken, cells;
    int n = 0;
    forEach(b, [&](Coord origin) {
        cells.clear();
        units(origin, cells);
        for (Coord c : cells) {
            if (!b.holds(c)) return;
            for (Coord t : taken)
                if (same(c, t)) return;
        }
        if (cells.empty() || !place(origin)) return;
        taken.insert(taken.end(), cells.begin(), cells.end());
        n++;
    });
    return n;
}

} // namespace editor

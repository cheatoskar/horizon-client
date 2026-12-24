// Checks area.h without the game: a grid that refuses occupied cells plays the map.
#include <stdio.h>

#include "../area.h"

using namespace editor;

static int g_bad = 0;
static void check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) g_bad++;
}

// A w x h x d block. Returns blocks placed; count[] says how often each cell was used.
static int run(Coord a, Coord b, uint32_t w, uint32_t h, uint32_t d, std::vector<int>& count, Coord refused = {99, 99, 99}) {
    count.assign(32 * 32 * 32, 0);
    auto units = [&](Coord o, std::vector<Coord>& out) {
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t z = 0; z < d; z++)
                for (uint32_t x = 0; x < w; x++) out.push_back({o.x + x, o.y + y, o.z + z});
    };
    return fillBox(Box(a, b), units, [&](Coord o) {
        if (same(o, refused)) return false;
        std::vector<Coord> cells;
        units(o, cells);
        for (Coord c : cells) count[c.y * 1024 + c.z * 32 + c.x]++;
        return true;
    });
}
static int used(const std::vector<int>& c) { int n = 0; for (int v : c) n += v != 0; return n; }
static int most(const std::vector<int>& c) { return *std::max_element(c.begin(), c.end()); }

int main() {
    std::vector<int> c;
    check(run({5, 1, 5}, {5, 1, 5}, 1, 1, 1, c) == 1, "one cell");
    check(run({9, 1, 7}, {5, 1, 3}, 1, 1, 1, c) == 25 && used(c) == 25 && most(c) == 1, "corners in any order: 5 x 5");
    check(run({1, 1, 1}, {4, 3, 2}, 1, 1, 1, c) == 24, "several levels");
    check(run({1, 1, 1}, {4, 1, 4}, 2, 1, 2, c) == 4 && used(c) == 16 && most(c) == 1, "2 x 2 block in 4 x 4: no overlap");
    check(run({1, 1, 1}, {5, 1, 5}, 2, 1, 2, c) == 4 && used(c) == 16 && most(c) == 1, "2 x 2 block in 5 x 5: nothing sticks out");
    check(run({1, 1, 1}, {1, 1, 1}, 2, 1, 1, c) == 0, "block wider than the area: nothing");
    check(run({1, 1, 1}, {3, 1, 3}, 1, 4, 1, c) == 9 && most(c) == 1, "higher block on one level");
    check(run({1, 1, 1}, {1, 6, 1}, 1, 2, 1, c) == 3 && most(c) == 1, "higher blocks stacked");
    check(run({1, 1, 1}, {3, 1, 3}, 1, 1, 1, c, {2, 1, 2}) == 8, "one refused cell is left out");
    check(Box({0, 0, 0}, {31, 31, 31}).cells() == 32768 && Box({0, 0, 0}, {31, 31, 31}).cells() > kMaxCells, "whole map is too large");
    check(Box({0, 0, 0}, {0xffffffff, 0, 0}).cells() > kMaxCells, "no overflow in the size");
    printf(g_bad ? "%d FAILED\n" : "all good\n", g_bad);
    return g_bad != 0;
}

// Tests for area.h without the game: shapes, mixes, names, commands, turning.
#include "../area.h"
#include "../complete.h"

#include <math.h>
#include <stdio.h>

using namespace editor;

static int g_failed = 0;
static void check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) g_failed++;
}
static const Coord kMap = {32, 32, 32};

int main() {
    std::string why;
    // areas
    check(Box({4, 1, 9}, {0, 1, 5}).cells() == 25 && Box({0, 0, 0}, {0xffffffff, 0, 0}).cells() == 0x100000000ull, "size of a box, no overflow");
    const Box b({2, 1, 2}, {6, 4, 6});
    check(boxCells(kMap, b, Shape::Box).count() == 100, "box 5 x 4 x 5");
    check(boxCells(kMap, b, Shape::Walls).count() == 64, "walls");
    check(boxCells(kMap, b, Shape::Shell).count() == 82, "shell");
    check(boxCells(kMap, Box({30, 0, 30}, {40, 0, 40}), Shape::Box).count() == 4, "cut off at the map's edge");
    uint32_t level = 0;
    bool rising = true;
    boxCells(kMap, b, Shape::Box).each([&](Coord c) { rising &= c.y >= level; level = c.y; });
    check(rising, "bottom level first");
    // round shapes
    const Coord m = {16, 10, 16};
    check(roundCells(kMap, m, Shape::Sphere, 0, 1).count() == 1, "sphere of one cell");
    check(roundCells(kMap, m, Shape::Sphere, 1, 1).count() == 19, "sphere, radius 1");
    const Cells full = roundCells(kMap, m, Shape::Sphere, 5, 1), hollow = roundCells(kMap, m, Shape::HollowSphere, 5, 1);
    check(full.has(m) && !hollow.has(m) && hollow.count() < full.count() && hollow.has({21, 10, 16}) && !full.has({22, 10, 16}), "hollow sphere");
    check(roundCells(kMap, m, Shape::Cylinder, 2, 3).count() == 63, "cylinder");
    check(roundCells(kMap, m, Shape::HollowCylinder, 2, 3).count() == 36, "tube");
    check(roundCells(kMap, m, Shape::Pyramid, 3, 0).count() == 25 + 9 + 1, "pyramid");
    check(roundCells(kMap, {0, 0, 0}, Shape::Sphere, 3, 1).count() > 0 && !roundCells(kMap, {0, 0, 0}, Shape::Sphere, 3, 1).has({31, 0, 0}), "sphere in the corner");
    check(lineCells(kMap, {1, 1, 1}, {5, 1, 1}).count() == 5 && lineCells(kMap, {3, 3, 3}, {3, 3, 3}).count() == 1 && lineCells(kMap, {9, 1, 1}, {1, 9, 5}).has({9, 1, 1}), "line");
    // directions
    Offset o = {};
    check(parseDirection("", 1, &o) && o.x == -1 && parseDirection("Up", 1, &o) && o.y == 1 && !parseDirection("x", 0, &o), "directions");
    bool turns = true;
    for (uint32_t d = 0; d < 4; d++) { // turning the direction's own step gives the next direction
        const Offset s = step(d), t = {turn(s, 1).x, 0, turn(s, 1).z}, n = step(d + 1);
        turns &= t.x == n.x && t.z == n.z;
    }
    check(turns, "turning goes north, east, south, west");
    Offset c = {1, 2, 4};
    int w = 3, d = 5;
    for (int i = 0; i < 4; i++) { c = turn(c, d); std::swap(w, d); check(c.x >= 0 && c.x < w && c.z >= 0 && c.z < d, "a turned cell stays in the area"); }
    check(c.x == 1 && c.y == 2 && c.z == 4, "four turns: back again");
    // mirror images
    bool there = true;
    for (Across a : {Across::X, Across::Z})
        for (uint32_t i = 0; i < 4; i++) { // the step of the mirrored direction is the mirrored step
            const Offset s1 = step(i), t = step(mirrored(i, a));
            there &= mirrored(mirrored(i, a), a) == i && t.x == (a == Across::X ? -s1.x : s1.x) && t.z == (a == Across::Z ? -s1.z : s1.z);
        }
    check(there, "mirrored directions, twice is back");
    const Offset m1 = mirrored({0, 2, 3}, 4, 6, Across::X), m2 = mirrored({0, 2, 3}, 4, 6, Across::Z);
    check(m1.x == 3 && m1.y == 2 && m1.z == 3 && m2.x == 0 && m2.z == 2, "mirrored cells");
    // a curve between north and east (looks like itself turned by one), and a pair of two blocks
    const MirrorPair pairs[] = {{"Curve", true, "Curve", 1}, {"Left", true, "Right", 0}, {"Right", true, "Left", 0}};
    std::string partner;
    uint32_t to = 0;
    bool curve = true;
    for (Across a : {Across::X, Across::Z})
        for (uint32_t i = 0; i < 4; i++) {
            const uint32_t other = (i + 3) & 3; // the curve opens to i and to the direction before it
            curve &= mirrorImage(pairs, 3, "Curve", true, i, a, &partner, &to);
            const uint32_t m0 = mirrored(i, a), m3 = mirrored(other, a);
            curve &= (to == m0 && ((to + 3) & 3) == m3) || (to == m3 && ((to + 3) & 3) == m0);
        }
    check(curve, "a curve stays a curve, turned the right way");
    check(mirrorImage(pairs, 3, "Left", true, 1, Across::X, &partner, &to) && partner == "Right" && to == 3, "left becomes right");
    check(!mirrorImage(pairs, 3, "Left", false, 0, Across::X, &partner, &to) && !mirrorImage(pairs, 3, "Other", true, 0, Across::X, &partner, &to), "unknown ones are not guessed");
    check(mirrorImage("Road", true, true, 1, Across::X, &partner, &to) && partner == "Road" && to == 3, "roads are their own image");
    // roads
    check(roadLinks(0, 3) == 0 && roadLinks(1, 2) == 4 && roadLinks(3, 1) == 10 && roadLinks(3, 0) == 5 && roadLinks(2, 0) == 3 && roadLinks(2, 1) == 6 && roadLinks(2, 2) == 12 && roadLinks(2, 3) == 9 && roadLinks(4, 3) == 11 && roadLinks(5, 0) == 15, "what a road is joined with");
    check(roadLinks(3, 2) == 5 && roadLinks(3, 3) == 10 && roadLinks(5, 2) == 15 && roadLinks(9, 0) == 0, "the same road the other way round, unknown shapes");
    bool same = true, quarter = true, mirrors = true;
    for (uint32_t l = 0; l < 16; l++) {
        uint32_t shape = 0, to1 = 0, shape2 = 0, to2 = 0;
        roadShape(l, &shape, &to1);
        same &= roadLinks(shape, to1) == l;
        roadShape(turnedLinks(l), &shape2, &to2);
        quarter &= shape == shape2 && (!shape || roadLinks(shape, (to1 + 1) & 3) == turnedLinks(l)); // as CreateBlock gets it
        roadShape(mirroredLinks(l, Across::X), &shape2, &to2);
        mirrors &= shape == shape2 && mirroredLinks(mirroredLinks(l, Across::X), Across::X) == l && mirroredLinks(l, Across::Z) == turnedLinks(turnedLinks(mirroredLinks(l, Across::X)));
    }
    check(same && quarter && mirrors, "roads turn and mirror with all their joints");
    check(mirroredLinks(3, Across::X) == 9 && mirroredLinks(1, Across::X) == 1 && mirroredLinks(1, Across::Z) == 4, "a curve in the mirror");
    // the middle stays
    const int once = turnedCorner(10, 6, 3, 32), twice = turnedCorner(once, 3, 6, 32);
    check(once == 11 && twice == 10 && turnedCorner(10, 3, 6, 32) == 9 && turnedCorner(0, 1, 8, 32) == 0 && turnedCorner(30, 1, 8, 32) == 24, "turned around the middle, inside the map");
    Offset held = {1, 0, 2};
    int hw = 4, hd = 5;
    for (int i = 0; i < 4; i++) { held = turn(held, hd); std::swap(hw, hd); }
    check(held.x == 1 && held.z == 2, "four quarters bring the held cell back");
    // the list of mirror images: every one mirrored again is the block itself
    static const MirrorPair kList[] = {
#include "../mirror_pairs.inc"
    };
    size_t odd = 0;
    for (const MirrorPair& q : kList) {
        std::string back;
        uint32_t turned = 9;
        const bool found = mirrorImage(q.name, q.ground, false, 0, Across::X, &partner, &to) && mirrorImage(partner, q.ground, false, to, Across::X, &back, &turned);
        if (!found || back != q.name || turned != 0) { odd++; if (odd <= 12) printf("     not the same way back: %s %d -> %s %u -> %s %u\n", q.name, q.ground, partner.c_str(), to, back.c_str(), turned); }
    }
    printf("     %u of %u pairs do not lead back\n", unsigned(odd), unsigned(mirrorPairs()));
    check(mirrorPairs() > 1000 && odd == 0, "the mirror list leads back");
    // mixes
    std::vector<MixItem> mix;
    check(parseMix("70%RoadMain, 30%air", &mix, &why) && mix.size() == 2 && mix[0].weight == 70 && mix[1].name == "air", "mix with percentages");
    check(parseMix("hand:r,Platform:e", &mix, &why) && mix[0].dir == kRandomDir && mix[1].dir == 1 && mix[0].weight == 1, "mix with directions");
    check(!parseMix("", &mix, &why) && !parseMix("a,,b", &mix, &why) && !parseMix("x%a", &mix, &why) && !parseMix("0%a", &mix, &why) && !parseMix("a:q", &mix, &why) && !parseMix("nan%a", &mix, &why), "wrong mixes");
    parseMix("70%A,30%B", &mix, &why);
    Random r = {12345};
    int first = 0;
    for (int i = 0; i < 10000; i++) first += pick(mix, r.next()) == 0;
    check(abs(first - 7000) < 200 && pick(mix, 0) == 0 && pick(mix, 0xffffffff) == 1, "percentages come out");
    // names
    const std::vector<std::string> names = {"StadiumRoadMain", "StadiumRoadMainTurbo", "StadiumPlatformRoad", "StadiumPool"};
    check(findName(names, "stadiumroadmain", &why) == 0 && findName(names, "RoadMain", &why) == 0 && findName(names, "pool", &why) == 3, "names, short and whole");
    check(findName(names, "road", &why) == -1 && why.find("3 blocks match") == 0 && findName(names, "nope", &why) == -1, "unclear names are not guessed");
    // commands
    Command cmd;
    check(parseCommand("//SET 50%A, 50%B", &cmd) && cmd.name == "set" && cmd.args.size() == 1 && cmd.args[0] == "50%A,50%B", "command with a mix");
    check(parseCommand("  sphere hand 5 ", &cmd) && cmd.name == "sphere" && cmd.args.size() == 2 && !parseCommand("//", &cmd) && !parseCommand("", &cmd), "command without slashes, empty ones");
    int n = 0;
    Coord at = {};
    check(parseInt("-3", -5, 5, &n) && n == -3 && !parseInt("6", -5, 5, &n) && !parseInt("3x", 0, 9, &n) && !parseInt("", 0, 9, &n), "numbers");
    check(parseCoord("12,1,20", &at) && at.x == 12 && at.z == 20 && !parseCoord("1,2", &at) && !parseCoord("1,2,3,4", &at) && !parseCoord("a,2,3", &at), "coordinates");
    // suggestions
    const std::vector<CommandInfo> cmds = {{"set", "<block>", "a"}, {"replace", "[old] <new>", "b"}, {"sphere", "<block> <radius> [cursor]", "c"}, {"move", "[n] [dir]", "d"}, {"copy", "", "e"}};
    const std::vector<std::string> blocks = {"StadiumRoadMain", "StadiumRoadDirt", "StadiumPlatformRoad"};
    auto ask = [&](const char* line) { return suggest(line, std::string(line).size(), cmds, blocks); };
    Suggestions g = ask("//s");
    check(g.list.size() == 2 && g.list[0].text == "//set" && g.list[1].text == "//sphere" && g.from == 0 && g.to == 3, "commands that start with it");
    check(ask("").list.size() == cmds.size() && ask("//").list.size() == cmds.size(), "all commands for an empty line");
    g = ask("co");
    check(g.list.size() == 1 && g.list[0].text == "//copy" && !g.more, "a command without arguments is complete");
    check(ask("//rep").more, "a command with arguments goes on");
    g = ask("//set ");
    check(g.list.size() == 5 && g.list[0].text == "hand" && g.from == 6, "blocks after set");
    g = ask("//set 70%road");
    check(g.list.size() == 3 && g.list[0].text == "StadiumRoadMain" && g.list[2].text == "StadiumPlatformRoad" && g.from == 9, "blocks in a mix, the start of the name first");
    check(ask("//sphere hand ").list.empty() && ask("//sphere hand ").command, "nothing for a number, but the command is known");
    g = ask("//replace RoadMain a");
    check(!g.list.empty() && g.list[0].text == "air" && g.from == 19 && !g.more, "second word of replace");
    check(ask("//sphere hand 5 ").list.size() == 1 && ask("//sphere hand 5 c").list[0].text == "cursor", "the cursor instead of the last block");
    check(ask("//move 3 no").list.size() == 1 && ask("//move 3 no").list[0].text == "north", "directions");
    check(ask("//nonsense x").list.empty(), "nothing for an unknown command");
    printf(g_failed ? "%d FAILED\n" : "all good\n", g_failed);
    return g_failed ? 1 : 0;
}

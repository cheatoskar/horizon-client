#include "tools.h"

#include <algorithm>
#include <map>
#include <tuple>
#include <set>
#include <stdlib.h>
#include <windows.h>

namespace tools {
namespace {
using namespace editor;

constexpr size_t kMaxCells = 8192;
constexpr size_t kMaxModels = 400; // of a copy at the cursor, the frame shows the rest

// One copied block: the box it takes, relative to the clipboard's corner.
struct Piece {
    std::string name;
    bool road, ground;
    void* skin;
    Offset lo, hi;
    uint32_t dir, flags;
    uint32_t links; // roads: where they go on
};
struct Clipboard {
    std::vector<Piece> pieces;
    int w = 0, h = 0, d = 0;
    Offset held = {}; // the cell at the cursor while pasting: the middle of the lowest level, it stays there when the copy turns
};
constexpr uint32_t kShapeBits = 0x3f; // of Block::flags

State g_state = {{}, {}, Occupied::Replace, Mouse::Editor, false};
Coord g_last = {};     // the block the player placed last
bool g_hasLast = false;
bool g_resync = true;  // the newest blocks are not the player's
Coord g_cursor = {};   // the editor's, from the last frame
uint32_t g_dir = 0;
// Marking by mouse: what a click would take now, a whole block or the cell of the cursor.
Coord g_aim[2] = {};
Coord g_first[2] = {};   // what the first click took
uint32_t g_level = 0;    // the cursor's height when this step began: once the player changes it, the cursor counts
DWORD g_downAt = 0;
bool g_dragging = false; // the button that set the first corner is still down
Clipboard g_clip;
std::vector<std::string> g_names;
Random g_random = {0x9e3779b9};

Reply good(const std::string& s) { return {true, s}; }
Reply bad(const std::string& s) { return {false, s}; }
std::string str(int64_t n) { return std::to_string(n); }
std::string str(Coord c) { return str(c.x) + "," + str(c.y) + "," + str(c.z); }
std::string plural(size_t n, const char* word) { return str(int64_t(n)) + " " + word + (n == 1 ? "" : "s"); }

// One action on the open map.
struct Job {
    Session& s;
    const Command& cmd;
    Reply reply;
    bool changed = false;
    size_t placed = 0, removed = 0, refused = 0;
    std::string first; // the first block the game refused, and where

    const std::string& arg(size_t i) const { static const std::string none; return i < cmd.args.size() ? cmd.args[i] : none; }

    // ---- selection
    bool inMap(Coord c) const { return c.x < s.size.x && c.y < s.size.y && c.z < s.size.z; }
    bool selection(Box* out) {
        if (!g_state.set[0] || !g_state.set[1]) { reply = bad(g_state.set[0] ? "The other corner is missing" : "Set Pos 1 and Pos 2 first"); return false; }
        if (!inMap(g_state.pos[0]) || !inMap(g_state.pos[1])) { g_state.set[0] = g_state.set[1] = false; reply = bad("Set both positions first"); return false; }
        *out = Box(g_state.pos[0], g_state.pos[1]);
        return true;
    }
    void select(const Box& b) { g_state.pos[0] = b.lo; g_state.pos[1] = b.hi; }
    bool shifted(const Box& b, Offset o, int n, Box* out) const {
        const int v[6] = {int(b.lo.x) + o.x * n, int(b.lo.y) + o.y * n, int(b.lo.z) + o.z * n, int(b.hi.x) + o.x * n, int(b.hi.y) + o.y * n, int(b.hi.z) + o.z * n};
        for (int i = 0; i < 6; i++)
            if (v[i] < 0 || v[i] >= int(i % 3 == 0 ? s.size.x : i % 3 == 1 ? s.size.y : s.size.z)) return false;
        *out = Box({uint32_t(v[0]), uint32_t(v[1]), uint32_t(v[2])}, {uint32_t(v[3]), uint32_t(v[4]), uint32_t(v[5])});
        return true;
    }

    // ---- blocks
    const std::vector<std::string>& names() {
        g_names = s.names();
        return g_names;
    }
    struct Choice { void* info; int dir; }; // info null = air
    bool resolve(const std::string& text, std::vector<MixItem>* mix, std::vector<Choice>* out) {
        std::string why;
        if (text.empty()) { reply = bad("Which block? A name, hand or air"); return false; }
        if (!parseMix(text, mix, &why)) { reply = bad(why); return false; }
        names();
        for (const MixItem& m : *mix) {
            void* i = nullptr;
            if (m.name == "hand") {
                i = s.chosen;
                if (!i) { reply = bad("No block chosen in the editor"); return false; }
            } else if (m.name != "air") {
                const int at = findName(g_names, m.name, &why);
                if (at < 0) { reply = bad(why); return false; }
                i = s.info(size_t(at));
                if (!i) { reply = bad("The game cannot load " + m.name); return false; }
            }
            if (i && !placeable(s.type(i))) { reply = bad(s.name(i) + " is terrain, not a block"); return false; }
            out->push_back({i, m.dir});
        }
        return true;
    }
    uint32_t direction(int dir, uint32_t otherwise) { return dir == kRandomDir ? g_random.next() >> 30 : dir == kCursorDir ? otherwise : uint32_t(dir); }

    std::vector<Block> touching(const Cells& cells) {
        std::vector<Block> out;
        std::vector<Coord> u;
        for (const Block& b : s.blocks()) {
            s.units(b.info, b.at, b.dir, &u);
            if (std::any_of(u.begin(), u.end(), [&](Coord c) { return cells.has(c); })) out.push_back(b);
        }
        return out;
    }
    // Removing one block changes others: some go with it, the roads next to it are built anew with another shape, and
    // what it had replaced comes back. So each one is looked up by its place, and what stands there afterwards goes too.
    void removeAll(std::vector<Block> list) {
        using Spot = std::tuple<void*, uint32_t, uint32_t, uint32_t>;
        const auto spot = [](const Block& b) { return Spot(b.info, b.at.x, b.at.y, b.at.z); };
        std::set<Spot> before, listed;
        Cells cleared(s.size);
        std::vector<Coord> u;
        for (const Block& b : s.blocks()) before.insert(spot(b));
        for (const Block& b : list) { listed.insert(spot(b)); s.units(b.info, b.at, b.dir, &u); add(&cleared, u); }
        for (int round = 0; round < 4 && !list.empty(); round++) {
            bool any = false;
            for (const Block& b : list) {
                void* node = nullptr;
                for (const Block& n : s.blocks())
                    if (spot(n) == spot(b) && (!node || n.node == b.node)) node = n.node;
                if (node && s.remove(node)) { removed++; changed = any = true; }
            }
            if (!any) return;
            list.clear();
            for (const Block& b : touching(cleared))
                if (listed.count(spot(b)) || !before.count(spot(b))) list.push_back(b);
        }
    }
    bool put(void* info, void* skin, Coord at, uint32_t dir, uint32_t flags) {
        const bool ok = g_state.occupied == Occupied::Overlap ? s.placeInto(info, skin, at, dir, flags) : s.place(info, skin, at, dir);
        (ok ? placed : refused)++;
        if (!ok && first.empty()) first = s.name(info) + " at " + str(at) + (s.why.empty() ? "" : ": " + s.why);
        changed |= ok;
        return ok;
    }
    // The game places every road cell on its own; this joins them again. links: where each one goes on.
    struct Road { Coord at; void* info; uint32_t links; };
    void joinRoads(const std::vector<Road>& roads) {
        using At = std::tuple<uint32_t, uint32_t, uint32_t>;
        if (roads.empty()) return;
        std::map<At, const Road*> own;
        std::map<At, void*> there;
        for (const Road& r : roads) own[At(r.at.x, r.at.y, r.at.z)] = &r;
        for (const Block& b : s.blocks())
            if (s.type(b.info) == kRoad) there[At(b.at.x, b.at.y, b.at.z)] = b.info;
        for (const Road& r : roads)
            for (uint32_t d = 0; d < 4; d++) {
                if (!(r.links >> d & 1)) continue;
                const Offset o = step(d);
                const Coord next = {r.at.x + o.x, r.at.y, r.at.z + o.z};
                const At a(r.at.x, r.at.y, r.at.z), b(next.x, next.y, next.z);
                const auto mine = there.find(a), other = there.find(b);
                if (mine == there.end() || other == there.end() || mine->second != r.info) continue; // refused, or no road there
                // one of these roads: only when both went on; one that stood here before: only the same kind
                const auto also = own.find(b);
                if (also != own.end() ? !(also->second->links >> ((d + 2) & 3) & 1) : other->second != r.info) continue;
                changed |= s.join(r.at, next);
            }
    }
    static uint32_t linksOf(const Block& b) { return roadLinks(b.flags & kShapeBits, b.dir); }
    void done(const std::string& extra = "") {
        std::string t;
        if (placed) t = plural(placed, "block") + " placed";
        if (removed) t += (t.empty() ? "" : ", ") + str(int64_t(removed)) + " removed";
        if (refused) t += (t.empty() ? "" : ", ") + str(int64_t(refused)) + " did not fit";
        if (t.empty()) t = "Nothing to do";
        if (!first.empty()) t += "\n" + first;
        reply = {placed || removed || !refused, t + extra};
    }

    // ---- filling
    void fill(const Cells& cells, const std::string& mixText) {
        std::vector<MixItem> mix;
        std::vector<Choice> choices;
        if (!resolve(mixText, &mix, &choices)) return;
        const size_t n = cells.count();
        if (n > kMaxCells) { reply = bad("Too large: " + str(int64_t(n)) + " cells, at most " + str(kMaxCells)); return; }
        const bool onlyAir = std::all_of(choices.begin(), choices.end(), [](const Choice& c) { return !c.info; });
        if (onlyAir) { removeAll(touching(cells)); done(); return; }
        Coord lo = s.size, hi = {0, 0, 0};
        cells.each([&](Coord c) {
            lo = {(std::min)(lo.x, c.x), (std::min)(lo.y, c.y), (std::min)(lo.z, c.z)};
            hi = {(std::max)(hi.x, c.x), (std::max)(hi.y, c.y), (std::max)(hi.z, c.z)};
        });
        // First where everything goes, then the map changes: nothing is removed when nothing can take its place.
        struct Target { void* info; Coord at; uint32_t dir; };
        std::vector<Target> targets;
        size_t tooLarge = 0;
        bool someAir = false;
        Cells taken(s.size);
        std::vector<Coord> u;
        cells.each([&](Coord c) {
            if (taken.has(c)) return;
            const Choice& choice = choices[pick(mix, g_random.next())];
            if (!choice.info) { someAir = true; return; }
            const uint32_t dir = direction(choice.dir, s.dir);
            // larger blocks tile the area and stay inside it, only where the area is too narrow for one they reach out
            s.units(choice.info, c, dir, &u);
            Coord a = c, b = c;
            for (Coord x : u) { a = Box(a, x).lo; b = Box(b, x).hi; }
            const bool wideX = b.x - a.x > hi.x - lo.x, wideY = b.y - a.y > hi.y - lo.y, wideZ = b.z - a.z > hi.z - lo.z;
            for (Coord x : u) {
                if (!inMap(x)) { tooLarge++; return; }
                if (taken.has(x)) return;
                if (cells.has(x)) continue;
                const bool out = x.x < lo.x || x.x > hi.x ? wideX : x.y < lo.y || x.y > hi.y ? wideY : x.z < lo.z || x.z > hi.z ? wideZ : false;
                if (!out) return;
            }
            for (Coord x : u) taken.add(int(x.x), int(x.y), int(x.z));
            targets.push_back({choice.info, c, dir});
        });
        if (targets.empty() && !someAir) { reply = bad(tooLarge ? "The block is too large for this place" : "The block does not fit into the area"); return; }
        std::vector<Block> before;
        if (g_state.occupied == Occupied::Replace) {
            cells.each([&](Coord c) { if (someAir) taken.add(int(c.x), int(c.y), int(c.z)); });
            before = touching(taken);
            for (const Block& b : before) s.keep(b.skin);
            removeAll(before);
        }
        for (const Target& t : targets) put(t.info, nullptr, t.at, t.dir, 0);
        // one cell wide: a road like one drawn with the mouse. A wider area stays single cells, it has no direction.
        if (lo.x == hi.x || lo.z == hi.z) {
            std::vector<Road> roads;
            for (const Target& t : targets)
                if (s.type(t.info) == kRoad) roads.push_back({t.at, t.info, lo.x == hi.x ? 1u | 4u : 2u | 8u});
            std::vector<Road> inside;
            for (const Road& r : roads) { // not beyond the area
                Road own = r;
                for (uint32_t d = 0; d < 4; d++) {
                    const Offset o = step(d);
                    if (std::none_of(roads.begin(), roads.end(), [&](const Road& q) { return q.info == r.info && same(q.at, {r.at.x + o.x, r.at.y, r.at.z + o.z}); })) own.links &= ~(1u << d);
                }
                inside.push_back(own);
            }
            joinRoads(inside);
        }
        if (!placed && removed && !targets.empty()) { // the game refused every one: what was there comes back
            for (const Block& b : before) s.placeInto(b.info, b.skin, b.at, b.dir, b.flags);
            reply = bad("The game refuses this block here" + (s.why.empty() ? std::string() : "\n" + s.why));
            return;
        }
        done();
    }

    // ---- all or nothing
    using Key = std::tuple<void*, uint32_t, uint32_t, uint32_t, uint32_t>;
    static Key key(const Block& b) { return Key(b.info, b.at.x, b.at.y, b.at.z, b.dir); }
    // The map's blocks as they were: what came since goes, what is missing comes back.
    void restore(const std::vector<Block>& before) {
        std::multiset<Key> want, have;
        for (const Block& b : before) want.insert(key(b));
        std::vector<Block> extra;
        for (const Block& b : s.blocks()) {
            const auto i = want.find(key(b));
            if (i == want.end()) extra.push_back(b);
            else want.erase(i);
        }
        removeAll(extra);
        for (const Block& b : s.blocks()) have.insert(key(b));
        for (const Block& b : before) {
            const auto i = have.find(key(b));
            if (i != have.end()) have.erase(i);
            else changed |= s.placeInto(b.info, b.skin, b.at, b.dir, b.flags);
        }
        // roads that stood next to a removed one let go of it
        std::vector<Road> roads;
        for (const Block& b : before)
            if (s.type(b.info) == kRoad) roads.push_back({b.at, b.info, linksOf(b)});
        joinRoads(roads);
    }

    // ---- clipboard
    Clipboard take(const Box& b, const std::vector<Block>& list) {
        Clipboard c;
        c.w = int(b.hi.x - b.lo.x) + 1; c.h = int(b.hi.y - b.lo.y) + 1; c.d = int(b.hi.z - b.lo.z) + 1;
        c.held = {(c.w - 1) / 2, 0, (c.d - 1) / 2};
        std::vector<Coord> u;
        for (const Block& x : list) {
            s.units(x.info, x.at, x.dir, &u);
            if (u.empty()) continue;
            Coord lo = u[0], hi = u[0];
            for (Coord v : u) { lo = Box(lo, v).lo; hi = Box(hi, v).hi; }
            s.keep(x.skin);
            c.pieces.push_back({s.name(x.info), s.type(x.info) == kRoad, (x.flags & 0x1000) != 0, x.skin, {int(lo.x) - int(b.lo.x), int(lo.y) - int(b.lo.y), int(lo.z) - int(b.lo.z)},
                                {int(hi.x) - int(b.lo.x), int(hi.y) - int(b.lo.y), int(hi.z) - int(b.lo.z)}, x.dir, x.flags,
                                s.type(x.info) == kRoad ? linksOf(x) : 0});
        }
        std::stable_sort(c.pieces.begin(), c.pieces.end(), [](const Piece& p, const Piece& q) { return p.lo.y < q.lo.y; });
        return c;
    }
    struct Target { const Piece* piece; void* info; Coord at; std::vector<Coord> cells; };
    // Where the blocks of a copy go. Those outside the map or unknown here count as refused.
    std::vector<Target> plan(const Clipboard& c, Offset at) {
        if (g_names.empty()) names();
        std::map<std::string, void*> infos;
        std::vector<Target> targets;
        const Cells map(s.size);
        std::vector<Coord> u;
        for (const Piece& p : c.pieces) {
            if (!infos.count(p.name)) {
                std::string why;
                const int i = findName(g_names, p.name, &why);
                infos[p.name] = i < 0 ? nullptr : s.info(size_t(i));
            }
            void* info = infos[p.name];
            const Offset lo = {at.x + p.lo.x, at.y + p.lo.y, at.z + p.lo.z}, hi = {at.x + p.hi.x, at.y + p.hi.y, at.z + p.hi.z};
            if (!info || !map.inside(lo.x, lo.y, lo.z) || !map.inside(hi.x, hi.y, hi.z)) { refused++; continue; }
            const Coord corner = {uint32_t(lo.x), uint32_t(lo.y), uint32_t(lo.z)};
            s.units(info, corner, p.dir, &u);
            if (u.empty()) { refused++; continue; }
            Coord least = u[0];
            for (Coord v : u) least = Box(least, v).lo;
            // the block's own cell is not always the lowest corner of what it takes
            const Coord cell = {corner.x + corner.x - least.x, corner.y + corner.y - least.y, corner.z + corner.z - least.z};
            for (Coord& v : u) v = {v.x + corner.x - least.x, v.y + corner.y - least.y, v.z + corner.z - least.z};
            targets.push_back({&p, info, cell, u});
        }
        return targets;
    }
    static void add(Cells* cells, const std::vector<Coord>& list) { for (Coord v : list) cells->add(int(v.x), int(v.y), int(v.z)); }
    void put(const Clipboard& c, Offset at) {
        const std::vector<Target> targets = plan(c, at);
        Cells cells(s.size);
        for (const Target& t : targets) add(&cells, t.cells);
        if (g_state.occupied == Occupied::Replace) removeAll(touching(cells));
        std::vector<Road> roads;
        for (const Target& t : targets)
            if (put(t.info, t.piece->skin, t.at, t.piece->dir, t.piece->flags) && t.piece->road) roads.push_back({t.at, t.info, t.piece->links});
        if (g_state.occupied != Occupied::Overlap) joinRoads(roads); // placeInto keeps their shapes
    }
    static void rotate(Clipboard* c) {
        for (Piece& p : c->pieces) {
            const Offset a = turn(p.lo, c->d), b = turn(p.hi, c->d);
            p.lo = {(std::min)(a.x, b.x), a.y, (std::min)(a.z, b.z)};
            p.hi = {(std::max)(a.x, b.x), b.y, (std::max)(a.z, b.z)};
            p.dir = (p.dir + 1) & 3;
            p.links = turnedLinks(p.links);
        }
        c->held = turn(c->held, c->d);
        std::swap(c->w, c->d);
    }
    // Blocks without a known mirror image stay as they are: their names.
    static std::set<std::string> mirror(Clipboard* c, Across a) {
        std::set<std::string> without;
        for (Piece& p : c->pieces) {
            if (!mirrorImage(std::string(p.name), p.ground, p.road, p.dir, a, &p.name, &p.dir)) { without.insert(p.name); continue; }
            const Offset one = editor::mirrored(p.lo, c->w, c->d, a), other = editor::mirrored(p.hi, c->w, c->d, a);
            p.lo = {(std::min)(one.x, other.x), one.y, (std::min)(one.z, other.z)};
            p.hi = {(std::max)(one.x, other.x), other.y, (std::max)(one.z, other.z)};
            if (p.road && p.links) { // a curve looks another way than its direction alone tells
                uint32_t shape = 0;
                p.links = mirroredLinks(p.links, a);
                roadShape(p.links, &shape, &p.dir);
                p.flags = (p.flags & ~kShapeBits) | shape;
            }
        }
        c->held = editor::mirrored(c->held, c->w, c->d, a);
        return without;
    }
    // No word: left and right as the cursor points. A direction: the way it goes, as in WorldEdit.
    bool axis(Across* out) {
        Offset o = step(s.dir);
        *out = o.x ? Across::Z : Across::X;
        if (arg(0).empty()) return true;
        if (!parseDirection(arg(0), s.dir, &o) || o.y) { reply = bad("north, east, south or west"); return false; }
        *out = o.x ? Across::X : Across::Z;
        return true;
    }
    // False, with the reason: not one of the blocks has a mirror image.
    bool mirrored(Clipboard* c, Across a, std::string* note) {
        const std::set<std::string> without = mirror(c, a);
        std::string names;
        for (const std::string& n : without) names += (names.empty() ? "" : ", ") + n;
        if (std::all_of(c->pieces.begin(), c->pieces.end(), [&](const Piece& p) { return without.count(p.name) != 0; })) {
            reply = bad("No mirror image known: " + names);
            return false;
        }
        if (!names.empty()) *note = "\nNo mirror image, left as they are: " + names;
        return true;
    }

    // Takes the blocks away and puts clip at "to" instead, all or nothing.
    void bring(const std::vector<Block>& list, const Clipboard& clip, const Box& to, const std::string& extra = "") {
        const std::vector<Block> before = s.blocks();
        for (const Block& x : before) s.keep(x.skin);
        removeAll(list);
        removed = 0;
        put(clip, {int(to.lo.x), int(to.lo.y), int(to.lo.z)});
        const bool fits = !refused;
        if (!fits) restore(before);
        for (const Block& x : before) s.drop(x.skin);
        if (!fits) {
            reply = bad(first.empty() ? "The blocks would leave the map" : "The blocks do not fit there\n" + first);
            return;
        }
        select(to);
        done(extra);
    }

    static Offset atCursor(const Session& s) { return {int(s.cursor.x) - g_clip.held.x, int(s.cursor.y) - g_clip.held.y, int(s.cursor.z) - g_clip.held.z}; }
    void run();
};

// Optional "[number] [direction]" in either order.
bool countAndDirection(Job& j, size_t from, int* n, Offset* o) {
    *n = 1;
    *o = step(j.s.dir);
    for (size_t i = from; i < j.cmd.args.size(); i++)
        if (!parseInt(j.arg(i), 1, 255, n) && !parseDirection(j.arg(i), j.s.dir, o)) { j.reply = bad("Not a number or direction: " + j.arg(i)); return false; }
    return true;
}

void Job::run() {
    const std::string& c = cmd.name;
    Box b({}, {});
    int n = 0;
    Offset o = {};
    if (c == "pos1" || c == "pos2" || c == "1" || c == "2") {
        // the buttons: the block placed last, the mouse is not on the map then. The keys: the cursor.
        Coord at = arg(0) == "last" && g_hasLast ? g_last : s.cursor;
        if (!cmd.args.empty() && arg(0) != "last" && !parseCoord(arg(0), &at)) { reply = bad("Position: x,y,z"); return; }
        if (!inMap(at)) { reply = bad("Outside the map"); return; }
        const int i = c.back() == '1' ? 0 : 1;
        g_state.pos[i] = at;
        g_state.set[i] = true;
        reply = good("Position " + str(i + 1) + ": " + str(at));
    } else if (c == "desel" || c == "deselect" || c == "sel") {
        g_state.set[0] = g_state.set[1] = false;
        reply = good("Selection cleared");
    } else if (c == "set" || c == "fill" || c == "walls" || c == "outline" || c == "faces" || c == "clear") {
        if (!selection(&b)) return;
        const Shape shape = c == "walls" ? Shape::Walls : c == "outline" || c == "faces" ? Shape::Shell : Shape::Box;
        fill(boxCells(s.size, b, shape), c == "clear" ? "air" : arg(0).empty() && c == "fill" ? "hand" : arg(0));
    } else if (c == "line") {
        if (!selection(&b)) return;
        fill(lineCells(s.size, g_state.pos[0], g_state.pos[1]), arg(0));
    } else if (c == "sphere" || c == "hsphere" || c == "cyl" || c == "hcyl" || c == "pyramid" || c == "hpyramid") {
        // around the block placed last: on the way to the sheet the mouse takes the cursor along
        const bool atCursor = !g_hasLast || (!cmd.args.empty() && cmd.args.back() == "cursor");
        const size_t words = cmd.args.size() - (!cmd.args.empty() && cmd.args.back() == "cursor");
        int height = 1;
        if (words < 2 || !parseInt(arg(1), 1, 64, &n) || (words > 2 && !parseInt(arg(2), 1, 255, &height))) {
            reply = bad("//" + c + " <block> <radius>" + (c == "cyl" || c == "hcyl" ? " [height]" : "") + " [cursor]");
            return;
        }
        const Coord center = atCursor ? s.cursor : g_last;
        if (!inMap(center)) { reply = bad("Outside the map"); return; }
        const Shape shape = c == "sphere" ? Shape::Sphere : c == "hsphere" ? Shape::HollowSphere : c == "cyl" ? Shape::Cylinder : c == "hcyl" ? Shape::HollowCylinder : c == "pyramid" ? Shape::Pyramid : Shape::HollowPyramid;
        fill(roundCells(s.size, center, shape, n, height), arg(0));
        if (reply.ok) reply.text += (atCursor ? "\nAt the cursor: " : "\nAt your last block: ") + str(center);
    } else if (c == "replace") {
        if (!selection(&b)) return;
        std::vector<MixItem> mix;
        std::vector<Choice> choices;
        const std::string mask = cmd.args.size() > 1 ? arg(0) : "";
        if (!resolve(cmd.args.size() > 1 ? arg(1) : arg(0), &mix, &choices)) return;
        // the mask is one block, or several with commas: found like in a mix
        std::vector<MixItem> maskMix;
        std::vector<Choice> maskInfos;
        if (!mask.empty() && !resolve(mask, &maskMix, &maskInfos)) return;
        std::vector<Block> list = touching(boxCells(s.size, b, Shape::Box));
        if (!mask.empty())
            list.erase(std::remove_if(list.begin(), list.end(), [&](const Block& x) {
                return std::none_of(maskInfos.begin(), maskInfos.end(), [&](const Choice& m) { return m.info == x.info; });
            }), list.end());
        removeAll(list);
        std::vector<Road> roads;
        for (const Block& x : list) {
            const Choice& choice = choices[pick(mix, g_random.next())];
            if (!choice.info || !put(choice.info, nullptr, x.at, direction(choice.dir, x.dir), 0)) continue;
            if (s.type(choice.info) == kRoad && s.type(x.info) == kRoad) roads.push_back({x.at, choice.info, linksOf(x)});
        }
        joinRoads(roads); // one road for another keeps its way
        done();
    } else if (c == "copy" || c == "cut") {
        if (!selection(&b)) return;
        const std::vector<Block> list = touching(boxCells(s.size, b, Shape::Box));
        if (list.empty()) { reply = bad("No blocks in the selection"); return; }
        g_clip = take(b, list);
        if (c == "cut") removeAll(list);
        const size_t stayed = c == "cut" ? touching(boxCells(s.size, b, Shape::Box)).size() : 0;
        reply = good(plural(g_clip.pieces.size(), "block") + (c == "cut" ? " cut" : " copied") + (stayed ? ", " + str(int64_t(stayed)) + " could not be removed" : ""));
    } else if (c == "paste") {
        if (g_clip.pieces.empty()) { reply = bad("Nothing copied"); return; }
        const Offset at = atCursor(s);
        put(g_clip, at);
        if (placed) { // Turn, Mirror and Move go on with what was just put there
            const auto in = [](int v, uint32_t size) { return uint32_t((std::max)(0, (std::min)(v, int(size) - 1))); };
            select(Box({in(at.x, s.size.x), in(at.y, s.size.y), in(at.z, s.size.z)},
                       {in(at.x + g_clip.w - 1, s.size.x), in(at.y + g_clip.h - 1, s.size.y), in(at.z + g_clip.d - 1, s.size.z)}));
        }
        done();
    } else if (c == "rotate") {
        n = 90;
        if (g_clip.pieces.empty()) { reply = bad("Nothing copied"); return; }
        if ((!arg(0).empty() && !parseInt(arg(0), -270, 270, &n)) || n % 90) { reply = bad("90, 180 or 270"); return; }
        for (int i = 0; i < ((n / 90) & 3); i++) rotate(&g_clip);
        reply = good("Copy turned by " + str(n));
    } else if (c == "flip") {
        Across a = Across::X;
        if (g_clip.pieces.empty()) { reply = bad("Nothing copied"); return; }
        std::string note;
        if (axis(&a) && mirrored(&g_clip, a, &note)) reply = good("Copy mirrored" + note);
    } else if (c == "mirror" || c == "turn") {
        Across a = Across::X;
        n = 90;
        if (!selection(&b)) return;
        if (c == "mirror" ? !axis(&a) : !arg(0).empty() && !parseInt(arg(0), -270, 270, &n)) { if (c == "turn") reply = bad("90, 180 or 270"); return; }
        if (n % 90) { reply = bad("90, 180 or 270"); return; }
        const std::vector<Block> list = touching(boxCells(s.size, b, Shape::Box));
        if (list.empty()) { reply = bad("No blocks in the selection"); return; }
        Clipboard clip = take(b, list);
        std::string extra;
        if (c == "mirror" && !mirrored(&clip, a, &extra)) return;
        for (int i = 0; c == "turn" && i < ((n / 90) & 3); i++) rotate(&clip);
        const int w = int(b.hi.x - b.lo.x) + 1, d = int(b.hi.z - b.lo.z) + 1;
        if (clip.w > int(s.size.x) || clip.d > int(s.size.z)) { reply = bad("Outside the map"); return; }
        // around its middle
        const Coord lo = {uint32_t(turnedCorner(int(b.lo.x), w, clip.w, int(s.size.x))), b.lo.y, uint32_t(turnedCorner(int(b.lo.z), d, clip.d, int(s.size.z)))};
        bring(list, clip, Box(lo, {lo.x + uint32_t(clip.w) - 1, b.hi.y, lo.z + uint32_t(clip.d) - 1}), extra);
    } else if (c == "move" || c == "stack") {
        Box to({}, {});
        if (!selection(&b) || !countAndDirection(*this, 0, &n, &o)) return;
        const std::vector<Block> list = touching(boxCells(s.size, b, Shape::Box));
        if (list.empty()) { reply = bad("No blocks in the selection"); return; }
        const Clipboard clip = take(b, list);
        if (c == "move") {
            if (!shifted(b, o, n, &to)) { reply = bad("Outside the map"); return; }
            bring(list, clip, to);
            return;
        } else {
            const int size = o.x ? clip.w : o.y ? clip.h : clip.d;
            for (int i = 1; i <= n && shifted(b, o, size * i, &to); i++) put(clip, {int(to.lo.x), int(to.lo.y), int(to.lo.z)});
        }
        done();
    } else if (c == "shift" || c == "expand" || c == "contract") {
        if (!selection(&b) || !countAndDirection(*this, 0, &n, &o)) return;
        Box to = b;
        if (c == "shift") {
            if (!shifted(b, o, n, &to)) { reply = bad("Outside the map"); return; }
        } else {
            // one side moves: the far one outwards, or for contract the near one inwards
            Coord lo = b.lo, hi = b.hi;
            const bool up = o.x + o.y + o.z > 0, expand = c == "expand";
            uint32_t& side = (up == expand ? (o.x ? hi.x : o.y ? hi.y : hi.z) : (o.x ? lo.x : o.y ? lo.y : lo.z));
            const int limit = int(o.x ? s.size.x : o.y ? s.size.y : s.size.z) - 1;
            const int other = int(up == expand ? (o.x ? lo.x : o.y ? lo.y : lo.z) : (o.x ? hi.x : o.y ? hi.y : hi.z));
            int v = (std::max)(0, (std::min)(limit, int(side) + (up ? n : -n)));
            if (!expand) v = up ? (std::min)(v, other) : (std::max)(v, other);
            side = uint32_t(v);
            to = Box(lo, hi);
        }
        select(to);
        reply = good("Selection: " + str(to.lo) + " to " + str(to.hi));
    } else if (c == "size") {
        if (!selection(&b)) return;
        reply = good(str(b.hi.x - b.lo.x + 1) + " x " + str(b.hi.y - b.lo.y + 1) + " x " + str(b.hi.z - b.lo.z + 1) + ", " + str(int64_t(b.cells())) + " cells");
    } else if (c == "count" || c == "distr") {
        if (!selection(&b)) return;
        std::map<std::string, size_t> found;
        size_t all = 0;
        for (const Block& x : touching(boxCells(s.size, b, Shape::Box))) {
            const std::string name = s.name(x.info);
            if (!contains(name, arg(0))) continue;
            found[name]++;
            all++;
        }
        std::vector<std::pair<std::string, size_t>> order(found.begin(), found.end());
        std::stable_sort(order.begin(), order.end(), [](const auto& p, const auto& q) { return p.second > q.second; });
        std::string t = plural(all, "block");
        for (size_t i = 0; c == "distr" && i < order.size(); i++) t += "\n" + str(int64_t(order[i].second * 100 / all)) + "%  " + order[i].first + " (" + str(int64_t(order[i].second)) + ")";
        reply = good(t);
    } else if (c == "blocks" || c == "search") {
        std::string t;
        size_t hits = 0;
        for (const std::string& name : names())
            if (contains(name, arg(0)) && ++hits <= 40) t += "\n" + name;
        reply = good(plural(hits, "block") + (hits > 40 ? ", the first 40:" : "") + t);
    } else if (c == "hand") {
        reply = s.chosen ? good(s.name(s.chosen)) : bad("No block chosen in the editor");
    } else {
        reply = bad("Unknown command: " + c + ". //help lists them");
    }
}

void action(Session& s, void* user) {
    auto* io = static_cast<std::pair<const Command*, Reply>*>(user);
    g_random.state ^= GetTickCount();
    if (!g_random.state) g_random.state = 1;
    Job j{s, *io->first, bad("")};
    j.run();
    if (j.changed) s.finish();
    io->second = j.reply;
}
} // namespace

State& state() { return g_state; }
const std::vector<std::string>& knownNames() { return g_names; }

// The order is the one of the suggestions: what is used most comes first.
const std::vector<editor::CommandInfo>& commandList() {
    static const std::vector<editor::CommandInfo> list = {
        {"set", "<block>", "fills the area"},
        {"replace", "[old] <new>", "swaps blocks"},
        {"clear", "", "empties the area"},
        {"copy", "", "remembers the area"},
        {"paste", "", "copy at the cursor"},
        {"undo", "[n]", "back"},
        {"redo", "[n]", "forward"},
        {"cut", "", "copy and clear"},
        {"rotate", "[90]", "turns the copy"},
        {"flip", "[dir]", "mirrors the copy"},
        {"turn", "[90]", "turns the area"},
        {"mirror", "[dir]", "mirrors the area"},
        {"walls", "<block>", "four sides"},
        {"outline", "<block>", "all six sides"},
        {"line", "<block>", "pos 1 to pos 2"},
        {"move", "[n] [dir]", "moves the blocks"},
        {"stack", "[n] [dir]", "repeats the blocks"},
        {"sphere", "<block> <radius> [cursor]", "at your last block"},
        {"hsphere", "<block> <radius> [cursor]", "hollow"},
        {"cyl", "<block> <radius> [height] [cursor]", "at your last block"},
        {"hcyl", "<block> <radius> [height] [cursor]", "hollow"},
        {"pyramid", "<block> <size> [cursor]", "at your last block"},
        {"hpyramid", "<block> <size> [cursor]", "hollow"},
        {"pos1", "[last]", "first corner"},
        {"pos2", "[last]", "other corner"},
        {"desel", "", "forgets the area"},
        {"expand", "[n] [dir]", "larger area"},
        {"contract", "[n] [dir]", "smaller area"},
        {"shift", "[n] [dir]", "moves the area only"},
        {"size", "", "of the area"},
        {"count", "[block]", "in the area"},
        {"distr", "", "blocks in percent"},
        {"blocks", "[word]", "finds names"},
        {"hand", "", "the chosen block"},
        {"help", "", "all commands"},
    };
    return list;
}

Reply command(void* app, const std::string& line) {
    Command cmd;
    if (!parseCommand(line, &cmd)) return bad("");
    if (g_state.broken) return bad("Stopped after an error. Restart the game.");
    Result r = Result::Ok;
    std::pair<const Command*, Reply> io(&cmd, good(""));
    if (cmd.name == "help") {
        std::string t = "Commands";
        for (const editor::CommandInfo& i : commandList()) t += std::string("\n//") + i.name + (*i.args ? " " : "") + i.args + "   " + i.what;
        t += "\nMix: 70%RoadMain,30%air   Direction: RoadMain:n";
        return good(t);
    }
    if (cmd.name == "undo" || cmd.name == "redo") {
        int n = 1;
        if (!cmd.args.empty() && !parseInt(cmd.args[0], 1, 100, &n)) return bad("Not a number: " + cmd.args[0]);
        for (int i = 0; i < n && r == Result::Ok; i++) r = cmd.name == "undo" ? undo(app) : redo(app);
        io.second.text = cmd.name == "undo" ? "Undone" : "Redone";
    } else {
        r = run(app, action, &io);
    }
    if (r == Result::Failed) g_state.broken = true;
    if (r != Result::Ok) return bad(text(r));
    g_resync = true;
    showSelection(app, true);
    return io.second;
}

namespace {
// Remembers the block the player placed last, for the buttons Pos 1 and Pos 2.
void follow(Session& s) {
    static void* challenge = nullptr;
    static void* last = nullptr;
    static uint32_t total = 0;
    const uint32_t now = s.blockCount();
    void* newest = s.newest();
    Block b = {};
    const bool fresh = !g_resync && challenge == s.challenge && now >= total && newest != last && s.placedAfter(last, &b);
    if (fresh) {
        g_last = b.at;
        g_hasLast = true;
    }
    g_resync = false;
    challenge = s.challenge;
    last = newest;
    total = now;
}

// What pasting here would do. The cells for the frame: all that go in, or those left out when nothing does.
struct Preview {
    size_t fit = 0, replace = 0, out = 0;
    bool any = false;
    Cells cells{{0, 0, 0}};
};
Preview g_preview;
void previewPaste(Session& s, void*) {
    const Command none;
    Job j{s, none, bad("")};
    Preview p;
    p.cells = Cells(s.size);
    Cells left(s.size), used(s.size);
    std::vector<Coord> u;
    for (const Block& b : s.blocks()) { s.units(b.info, b.at, b.dir, &u); Job::add(&used, u); }
    const auto targets = j.plan(g_clip, Job::atCursor(s));
    std::vector<Model> models;
    p.out = j.refused;
    for (const Job::Target& t : targets) {
        const bool other = std::any_of(t.cells.begin(), t.cells.end(), [&](Coord c) { return used.has(c); });
        // a block that goes first cannot be asked about: the game only judges the map as it is
        const bool fits = g_state.occupied == Occupied::Overlap || (other ? g_state.occupied == Occupied::Replace : s.fits(t.info, t.at, t.piece->dir));
        fits ? p.fit++ : p.out++;
        p.replace += fits && other && g_state.occupied == Occupied::Replace;
        Job::add(fits ? &p.cells : &left, t.cells);
        if (fits && models.size() < kMaxModels) models.push_back({t.info, t.at, t.piece->dir, t.piece->flags & kShapeBits});
    }
    s.show(models);
    if (!p.fit) p.cells = left;
    p.any = p.cells.count() > 0;
    s.why.clear();
    g_preview = p;
}

// The blocks of the selection are only counted again when the selection or the number of blocks changed.
void lookAt(Session& s, void* user) {
    static Coord pos[2] = {};
    static bool set[2] = {};
    static uint32_t total = 0;
    static size_t count = 0;
    Info* out = static_cast<Info*>(user);
    out->block = s.name(s.chosen);
    out->blockFits = s.chosen && placeable(s.type(s.chosen));
    if (g_names.empty()) g_names = s.names();
    follow(s);
    out->moved = g_state.mouse != Mouse::Editor && (!same(g_cursor, s.cursor) || g_dir != s.dir);
    out->moved |= g_state.mouse != Mouse::Editor ? !s.bare : s.held; // the block at the cursor goes or comes back
    if (g_state.mouse == Mouse::First || g_state.mouse == Mouse::Second) {
        Coord aim[2] = {s.cursor, s.cursor};
        Block b = {};
        if (s.cursor.y == g_level && s.underMouse(&b)) {
            std::vector<Coord> u;
            s.units(b.info, b.at, b.dir, &u);
            aim[0] = aim[1] = b.at;
            for (Coord v : u) { aim[0] = Box(aim[0], v).lo; aim[1] = Box(aim[1], v).hi; }
        }
        out->moved |= !same(aim[0], g_aim[0]) || !same(aim[1], g_aim[1]);
        g_aim[0] = aim[0];
        g_aim[1] = aim[1];
    }
    // the game's key for turning a block turns the copy at the cursor
    if (g_state.mouse == Mouse::Paste)
        for (uint32_t i = 0; i < ((s.dir - g_dir) & 3); i++) Job::rotate(&g_clip);
    g_cursor = s.cursor;
    g_dir = s.dir;
    const bool both = g_state.set[0] && g_state.set[1];
    if (!both) { set[0] = false; return; }
    const uint32_t now = s.blockCount();
    if (!set[0] || !same(pos[0], g_state.pos[0]) || !same(pos[1], g_state.pos[1]) || now != total) {
        const Command none;
        Job j{s, none, bad("")};
        count = j.touching(boxCells(s.size, Box(g_state.pos[0], g_state.pos[1]), Shape::Box)).size();
        pos[0] = g_state.pos[0]; pos[1] = g_state.pos[1];
        set[0] = true;
        total = now;
    }
    const Box b(g_state.pos[0], g_state.pos[1]);
    out->blocks = count;
    out->area = str(b.hi.x - b.lo.x + 1) + " x " + str(b.hi.y - b.lo.y + 1) + " x " + str(b.hi.z - b.lo.z + 1) + " cells, " + plural(count, "block");
}
} // namespace

Info info(void* app) {
    Info i = {};
    if (g_state.broken) return i;
    const Result r = run(app, lookAt, &i);
    i.ready = r == Result::Ok;
    i.open = r == Result::Ok || r == Result::Busy;
    i.copied = g_clip.pieces.size();
    if (g_hasLast) i.last = str(g_last);
    if (g_state.mouse == Mouse::Paste) { i.fit = g_preview.fit; i.replace = g_preview.replace; i.out = g_preview.out; }
    if (r == Result::Failed) g_state.broken = true;
    return i;
}

void mouse(void* app, Mouse to) {
    if (g_state.broken || (to == Mouse::Paste && g_clip.pieces.empty())) return;
    g_state.mouse = to;
    g_dragging = false;
    g_level = g_cursor.y;
    g_aim[0] = g_aim[1] = g_cursor;
    showSelection(app, true);
}

Reply click(void* app, bool down) {
    const Mouse now = g_state.mouse;
    if (now == Mouse::Paste) {
        if (!down) return good("");
        mouse(app, Mouse::Editor);
        return command(app, "paste");
    }
    if (now == Mouse::First && down) {
        g_first[0] = g_aim[0];
        g_first[1] = g_aim[1];
        g_state.mouse = Mouse::Second;
        g_level = g_cursor.y;
        g_dragging = true;
        g_downAt = GetTickCount();
        showSelection(app, true);
        return good("Corner 1: " + str(g_first[0]));
    }
    // the second corner: another click, or letting go after a drag
    const bool dragged = !down && g_dragging && GetTickCount() - g_downAt > 250 && (!same(g_aim[0], g_first[0]) || !same(g_aim[1], g_first[1]));
    if (!down) g_dragging = false;
    if (now != Mouse::Second || (!down && !dragged)) return good("");
    g_state.mouse = Mouse::Editor;
    g_state.pos[0] = Box(g_first[0], g_aim[0]).lo; // blocks are in the area as a whole
    g_state.pos[1] = Box(g_first[1], g_aim[1]).hi;
    g_state.set[0] = g_state.set[1] = true;
    return command(app, "size");
}

void newMap() {
    editor::newMap();
    g_hasLast = false;
    g_resync = true;
    g_state.mouse = Mouse::Editor;
    g_state.set[0] = g_state.set[1] = false;
    g_state.broken = false; // the next map is a fresh one
    g_names.clear();
}

void showSelection(void* app, bool on) {
    static bool works = true; // only the frame is missing without it
    if (g_state.broken) return;
    if (editor::bareCursor(app, on && g_state.mouse != Mouse::Editor) == Result::Failed) { g_state.broken = true; return; }
    if (!works) return;
    if (on && g_state.mouse == Mouse::Paste) {
        const Result r = run(app, previewPaste, nullptr);
        if (r == Result::Failed) g_state.broken = true;
        if (r != Result::Ok) return;
        const Colour colour = g_preview.out ? Colour::Red : g_preview.replace ? Colour::Yellow : Colour::Green;
        works = outline(app, g_preview.any ? &g_preview.cells : nullptr, colour, true);
        return;
    }
    if (on && (g_state.mouse == Mouse::First || g_state.mouse == Mouse::Second) && mapSize(app).x) {
        const bool second = g_state.mouse == Mouse::Second;
        const Cells cells = boxCells(mapSize(app), Box(second ? Box(g_first[0], g_aim[0]).lo : g_aim[0], second ? Box(g_first[1], g_aim[1]).hi : g_aim[1]), Shape::Box);
        works = outline(app, &cells);
        return;
    }
    if (!on || (!g_state.set[0] && !g_state.set[1])) {
        works = outline(app, nullptr);
        return;
    }
    const Coord size = mapSize(app);
    if (!size.x) return;
    const Coord a = g_state.pos[g_state.set[0] ? 0 : 1], b = g_state.pos[g_state.set[1] ? 1 : 0]; // one corner: its cell
    const Cells cells = boxCells(size, Box(a, b), Shape::Box);
    works = outline(app, &cells);
}

} // namespace tools

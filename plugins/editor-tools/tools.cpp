#include "tools.h"

#include <algorithm>
#include <map>
#include <stdlib.h>
#include <windows.h>

namespace tools {
namespace {
using namespace editor;

constexpr size_t kMaxCells = 8192;

// One copied block: the box it takes, relative to the clipboard's corner.
struct Piece {
    std::string name;
    void* skin;
    Offset lo, hi;
    uint32_t dir, flags;
};
struct Clipboard {
    std::vector<Piece> pieces;
    int w = 0, h = 0, d = 0;
};

State g_state = {{}, {}, Occupied::Replace, false};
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

    const std::string& arg(size_t i) const { static const std::string none; return i < cmd.args.size() ? cmd.args[i] : none; }

    // ---- selection
    bool inMap(Coord c) const { return c.x < s.size.x && c.y < s.size.y && c.z < s.size.z; }
    bool selection(Box* out) {
        if (!g_state.set[0] || !g_state.set[1]) { reply = bad("Set both positions first"); return false; }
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
    // Removing one block may take others with it: each is looked up again before its turn.
    void removeAll(const std::vector<Block>& list) {
        for (const Block& b : list) {
            const std::vector<Block> now = s.blocks();
            if (std::none_of(now.begin(), now.end(), [&](const Block& n) { return n.node == b.node && n.info == b.info && same(n.at, b.at); })) continue;
            if (s.remove(b.node)) { removed++; changed = true; }
        }
    }
    bool put(void* info, void* skin, Coord at, uint32_t dir, uint32_t flags) {
        const bool ok = g_state.occupied == Occupied::Overlap ? s.placeInto(info, skin, at, dir, flags) : s.place(info, skin, at, dir);
        (ok ? placed : refused)++;
        changed |= ok;
        return ok;
    }
    void done(const std::string& extra = "") {
        std::string t;
        if (placed) t = plural(placed, "block") + " placed";
        if (removed) t += (t.empty() ? "" : ", ") + str(int64_t(removed)) + " removed";
        if (refused) t += (t.empty() ? "" : ", ") + str(int64_t(refused)) + " did not fit";
        if (t.empty()) t = "Nothing to do";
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
        if (g_state.occupied == Occupied::Replace || onlyAir) removeAll(touching(cells));
        Cells taken(s.size);
        std::vector<Coord> u;
        cells.each([&](Coord c) {
            if (taken.has(c)) return;
            const Choice& choice = choices[pick(mix, g_random.next())];
            if (!choice.info) return;
            const uint32_t dir = direction(choice.dir, s.dir);
            // larger blocks tile the area and stay inside it
            s.units(choice.info, c, dir, &u);
            for (Coord x : u)
                if (!cells.has(x) || taken.has(x)) return;
            if (!put(choice.info, nullptr, c, dir, 0)) return;
            for (Coord x : u) taken.add(int(x.x), int(x.y), int(x.z));
        });
        done();
    }

    // ---- clipboard
    Clipboard take(const Box& b, const std::vector<Block>& list) {
        Clipboard c;
        c.w = int(b.hi.x - b.lo.x) + 1; c.h = int(b.hi.y - b.lo.y) + 1; c.d = int(b.hi.z - b.lo.z) + 1;
        std::vector<Coord> u;
        for (const Block& x : list) {
            s.units(x.info, x.at, x.dir, &u);
            if (u.empty()) continue;
            Coord lo = u[0], hi = u[0];
            for (Coord v : u) { lo = Box(lo, v).lo; hi = Box(hi, v).hi; }
            s.keep(x.skin);
            c.pieces.push_back({s.name(x.info), x.skin, {int(lo.x) - int(b.lo.x), int(lo.y) - int(b.lo.y), int(lo.z) - int(b.lo.z)},
                                {int(hi.x) - int(b.lo.x), int(hi.y) - int(b.lo.y), int(hi.z) - int(b.lo.z)}, x.dir, x.flags});
        }
        std::stable_sort(c.pieces.begin(), c.pieces.end(), [](const Piece& p, const Piece& q) { return p.lo.y < q.lo.y; });
        return c;
    }
    void put(const Clipboard& c, Offset at) {
        names();
        std::map<std::string, void*> infos;
        struct Target { const Piece* piece; void* info; Coord at; };
        std::vector<Target> targets;
        Cells cells(s.size);
        std::vector<Coord> u;
        for (const Piece& p : c.pieces) {
            if (!infos.count(p.name)) {
                std::string why;
                const int i = findName(g_names, p.name, &why);
                infos[p.name] = i < 0 ? nullptr : s.info(size_t(i));
            }
            void* info = infos[p.name];
            const Offset lo = {at.x + p.lo.x, at.y + p.lo.y, at.z + p.lo.z}, hi = {at.x + p.hi.x, at.y + p.hi.y, at.z + p.hi.z};
            if (!info || !cells.inside(lo.x, lo.y, lo.z) || !cells.inside(hi.x, hi.y, hi.z)) { refused++; continue; }
            const Coord corner = {uint32_t(lo.x), uint32_t(lo.y), uint32_t(lo.z)};
            s.units(info, corner, p.dir, &u);
            if (u.empty()) { refused++; continue; }
            Coord least = u[0];
            for (Coord v : u) least = Box(least, v).lo;
            // the block's own cell is not always the lowest corner of what it takes
            const Coord cell = {corner.x + corner.x - least.x, corner.y + corner.y - least.y, corner.z + corner.z - least.z};
            for (Coord v : u) cells.add(int(v.x + corner.x - least.x), int(v.y + corner.y - least.y), int(v.z + corner.z - least.z));
            targets.push_back({&p, info, cell});
        }
        if (g_state.occupied == Occupied::Replace) removeAll(touching(cells));
        for (const Target& t : targets) put(t.info, t.piece->skin, t.at, t.piece->dir, t.piece->flags);
    }
    static void rotate(Clipboard* c) {
        for (Piece& p : c->pieces) {
            const Offset a = turn(p.lo, c->d), b = turn(p.hi, c->d);
            p.lo = {(std::min)(a.x, b.x), a.y, (std::min)(a.z, b.z)};
            p.hi = {(std::max)(a.x, b.x), b.y, (std::max)(a.z, b.z)};
            p.dir = (p.dir + 1) & 3;
        }
        std::swap(c->w, c->d);
    }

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
        Coord at = s.cursor;
        if (!cmd.args.empty() && !parseCoord(arg(0), &at)) { reply = bad("Position: x,y,z"); return; }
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
        int height = 1;
        if (!parseInt(arg(1), 1, 64, &n) || (cmd.args.size() > 2 && !parseInt(arg(2), 1, 255, &height))) {
            reply = bad("//" + c + " <block> <radius>" + (c == "cyl" || c == "hcyl" ? " [height]" : ""));
            return;
        }
        const Shape shape = c == "sphere" ? Shape::Sphere : c == "hsphere" ? Shape::HollowSphere : c == "cyl" ? Shape::Cylinder : c == "hcyl" ? Shape::HollowCylinder : c == "pyramid" ? Shape::Pyramid : Shape::HollowPyramid;
        fill(roundCells(s.size, s.cursor, shape, n, height), arg(0));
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
        for (const Block& x : list) {
            const Choice& choice = choices[pick(mix, g_random.next())];
            if (choice.info) put(choice.info, nullptr, x.at, direction(choice.dir, x.dir), 0);
        }
        done();
    } else if (c == "copy" || c == "cut") {
        if (!selection(&b)) return;
        const std::vector<Block> list = touching(boxCells(s.size, b, Shape::Box));
        if (list.empty()) { reply = bad("No blocks in the selection"); return; }
        g_clip = take(b, list);
        if (c == "cut") removeAll(list);
        reply = good(plural(g_clip.pieces.size(), "block") + (c == "cut" ? " cut" : " copied"));
    } else if (c == "paste") {
        if (g_clip.pieces.empty()) { reply = bad("Nothing copied"); return; }
        put(g_clip, {int(s.cursor.x), int(s.cursor.y), int(s.cursor.z)});
        done();
    } else if (c == "rotate") {
        n = 90;
        if (g_clip.pieces.empty()) { reply = bad("Nothing copied"); return; }
        if ((!arg(0).empty() && !parseInt(arg(0), -270, 270, &n)) || n % 90) { reply = bad("90, 180 or 270"); return; }
        for (int i = 0; i < ((n / 90) & 3); i++) rotate(&g_clip);
        reply = good("Copy turned by " + str(n));
    } else if (c == "move" || c == "stack") {
        Box to({}, {});
        if (!selection(&b) || !countAndDirection(*this, 0, &n, &o)) return;
        const std::vector<Block> list = touching(boxCells(s.size, b, Shape::Box));
        if (list.empty()) { reply = bad("No blocks in the selection"); return; }
        const Clipboard clip = take(b, list);
        if (c == "move") {
            if (!shifted(b, o, n, &to)) { reply = bad("Outside the map"); return; }
            removeAll(list);
            removed = 0;
            put(clip, {int(to.lo.x), int(to.lo.y), int(to.lo.z)});
            select(to);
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

const std::vector<std::string>& helpLines() {
    static const std::vector<std::string> lines = {
        "//pos1, //pos2 [x,y,z]", "//desel  //size  //count [name]  //distr",
        "//expand, //contract, //shift [n] [dir]", "//set, //walls, //outline, //line <block>",
        "//replace [old] <new>", "//sphere, //hsphere <block> <radius>",
        "//cyl, //hcyl <block> <radius> [height]", "//pyramid, //hpyramid <block> <size>",
        "//copy  //cut  //paste  //rotate [90]", "//move, //stack [n] [dir]",
        "//undo, //redo [n]", "//blocks [name]  //hand",
        "Block: RoadMain, hand, air or 70%RoadMain,30%air", "Direction of a block: RoadMain:n (n e s w, r = random)",
        "dir: n e s w up down",
    };
    return lines;
}

Reply command(void* app, const std::string& line) {
    Command cmd;
    if (!parseCommand(line, &cmd)) return bad("");
    if (g_state.broken) return bad("Stopped after an error. Restart the game.");
    Result r = Result::Ok;
    std::pair<const Command*, Reply> io(&cmd, good(""));
    if (cmd.name == "help") {
        std::string t = "Commands";
        for (const std::string& l : helpLines()) t += "\n" + l;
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
    showSelection(app, true);
    return io.second;
}

namespace {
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
    if (r == Result::Failed) g_state.broken = true;
    return i;
}

void newMap() {
    g_state.set[0] = g_state.set[1] = false;
    g_names.clear();
}

void showSelection(void* app, bool on) {
    static bool works = true; // only the frame is missing without it
    if (!works || g_state.broken) return;
    if (!on || !g_state.set[0] || !g_state.set[1]) {
        works = outline(app, nullptr);
        return;
    }
    const Coord size = mapSize(app);
    if (!size.x) return;
    const Cells cells = boxCells(size, Box(g_state.pos[0], g_state.pos[1]), Shape::Box);
    works = outline(app, &cells);
}

} // namespace tools

#pragma once
// Search in the game's own track and replay lists (TMNF/TMUF, host setting BrowserSearch): the pure part, unit-tested
// without a game (tests/unit_tests.cpp). The hooks and the game calls are in browsersearch.cpp; the code they rely on
// is in browsersearch_sites.h.
//
// Matching: one line of text, split at spaces into words; an entry matches when every word is found somewhere in its
// fields (name, file name, author, player, map, environment, time). TrackMania format codes ($o, $f00, $l[...]) are
// left out, case and accents do not count (e and é and E are the same letter).
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace horizon {
namespace bsearch {

// ------------------------------------------------------------------ the setting
// host.json "BrowserSearch": 1 on (also when the key is missing), 0 off; any other value counts as on.
constexpr int kSettingDefault = 1;
inline bool onFromSetting(int value) { return value != 0; }

// ------------------------------------------------------------------ text

// A TrackMania name without its format codes: $$ is a $, $ + 1..3 hex digits a colour, $l / $h / $p with an
// optional [link], any other letter after $ one code ($o $i $w $n $t $s $g $z $m $< $>).
inline std::wstring stripCodes(const wchar_t* s, size_t n) {
    std::wstring out;
    out.reserve(n);
    for (size_t i = 0; i < n; i++) {
        const wchar_t c = s[i];
        if (c != L'$') {
            out += c;
            continue;
        }
        if (i + 1 >= n) break;
        const wchar_t d = s[i + 1];
        auto hex = [](wchar_t h) { return (h >= L'0' && h <= L'9') || (h >= L'a' && h <= L'f') || (h >= L'A' && h <= L'F'); };
        if (d == L'$') {
            out += L'$';
            i++;
        } else if (hex(d)) {
            size_t k = 1;
            while (k < 3 && i + 1 + k < n && hex(s[i + 1 + k])) k++;
            i += k;
        } else if ((d == L'l' || d == L'L' || d == L'h' || d == L'H' || d == L'p' || d == L'P') && i + 2 < n && s[i + 2] == L'[') {
            size_t j = i + 3;
            while (j < n && s[j] != L']') j++;
            i = j < n ? j : n; // the link target is not part of the name
        } else {
            i++;
        }
    }
    return out;
}

// Appends c in lower case without accents (Latin-1 and Latin Extended-A by table, other letters by Windows' lower
// case). ß -> ss, æ -> ae, œ -> oe, þ -> th, ĳ -> ij.
inline void appendFolded(std::wstring& out, wchar_t c) {
    if (c < 0x80) {
        out += (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c + 32) : c;
        return;
    }
    if (c >= 0xc0 && c <= 0xff) {
        // 0xc0..0xff, lower case base letters; '*' = keep the character (× ÷), '1'/'2'/'3' = two letters
        static const char kLatin1[] = "aaaaaa1ceeeeiiiidnooooo*ouuuuy32aaaaaa1ceeeeiiiidnooooo*ouuuuy3y";
        const char m = kLatin1[c - 0xc0];
        if (m == '*') out += c;
        else if (m == '1') out += L"ae";
        else if (m == '2') out += L"ss";
        else if (m == '3') out += L"th";
        else out += static_cast<wchar_t>(m);
        return;
    }
    if (c >= 0x100 && c <= 0x17f) {
        struct Range {
            wchar_t from, to;
            const wchar_t* as;
        };
        static const Range kExtA[] = {
            {0x100, 0x105, L"a"}, {0x106, 0x10d, L"c"}, {0x10e, 0x111, L"d"}, {0x112, 0x11b, L"e"}, {0x11c, 0x123, L"g"},
            {0x124, 0x127, L"h"}, {0x128, 0x131, L"i"}, {0x132, 0x133, L"ij"}, {0x134, 0x135, L"j"}, {0x136, 0x138, L"k"},
            {0x139, 0x142, L"l"}, {0x143, 0x14b, L"n"}, {0x14c, 0x151, L"o"}, {0x152, 0x153, L"oe"}, {0x154, 0x159, L"r"},
            {0x15a, 0x161, L"s"}, {0x162, 0x167, L"t"}, {0x168, 0x173, L"u"}, {0x174, 0x175, L"w"}, {0x176, 0x178, L"y"},
            {0x179, 0x17e, L"z"}, {0x17f, 0x17f, L"s"},
        };
        for (const Range& r : kExtA)
            if (c >= r.from && c <= r.to) {
                out += r.as;
                return;
            }
    }
    wchar_t one[2] = {c, 0};
    CharLowerBuffW(one, 1);
    out += one[0];
}

// Format codes out, then lower case without accents.
inline std::wstring foldText(const wchar_t* s, size_t n) {
    const std::wstring plain = stripCodes(s, n);
    std::wstring out;
    out.reserve(plain.size());
    for (wchar_t c : plain) appendFolded(out, c);
    return out;
}
inline std::wstring foldText(const std::wstring& s) { return foldText(s.data(), s.size()); }

inline std::wstring widen(const char* s, size_t n) {
    if (!s || !n) return L"";
    const int w = MultiByteToWideChar(CP_UTF8, 0, s, static_cast<int>(n), nullptr, 0);
    if (w <= 0) return L"";
    std::wstring out(static_cast<size_t>(w), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, static_cast<int>(n), &out[0], w);
    return out;
}

inline std::string narrow(const std::wstring& s) {
    if (s.empty()) return "";
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0], n, nullptr, nullptr);
    return out;
}

// A race time as the lists can be searched for it: "0:45.12", "12:03.40" (minutes, seconds, hundredths); "" for none.
inline std::wstring timeText(int32_t ms) {
    if (ms <= 0) return L"";
    wchar_t b[32];
    const int32_t cs = (ms % 1000) / 10, s = (ms / 1000) % 60, m = ms / 60000;
    swprintf_s(b, L"%d:%02d.%02d", m, s, cs);
    return b;
}

// ------------------------------------------------------------------ the query

struct Query {
    std::wstring text;               // as typed (trimmed), for the dialog's start text and the log
    std::vector<std::wstring> words; // folded; all of them must be found
    bool empty() const { return words.empty(); }
};

inline Query parseQuery(const std::wstring& raw) {
    Query q;
    size_t a = 0, b = raw.size();
    auto space = [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == 0x3000 || c == 0xa0; };
    while (a < b && space(raw[a])) a++;
    while (b > a && space(raw[b - 1])) b--;
    q.text = raw.substr(a, b - a);
    const std::wstring folded = foldText(q.text);
    std::wstring word;
    for (wchar_t c : folded) {
        if (space(c)) {
            if (!word.empty()) q.words.push_back(word);
            word.clear();
        } else {
            word += c;
        }
    }
    if (!word.empty()) q.words.push_back(word);
    return q;
}

// haystack: folded fields, each one after a '\n' (a word never spans two fields).
inline bool matchFolded(const Query& q, const std::wstring& haystack) {
    for (const std::wstring& w : q.words)
        if (haystack.find(w) == std::wstring::npos) return false;
    return true;
}

// ------------------------------------------------------------------ one list entry

// What can be searched in one entry of the game's list. Maps: name, file, author (login), environment. Replays: name
// (the file name), player nickname and login, the map's name (when the map is in the track list) and author, time.
struct Entry {
    std::wstring name, file, author, nickname, login, map, collection;
    int32_t timeMs = -1;
};

inline void addField(std::wstring& hay, const std::wstring& raw) {
    if (raw.empty()) return;
    hay += L'\n';
    hay += foldText(raw);
}

inline std::wstring haystackOf(const Entry& e) {
    std::wstring h;
    addField(h, e.name);
    addField(h, e.file);
    addField(h, e.author);
    addField(h, e.nickname);
    addField(h, e.login);
    addField(h, e.map);
    addField(h, e.collection);
    addField(h, timeText(e.timeMs));
    return h;
}

// The decision the hooks make for one file entry of the game's list: the game's own answer first (it hides some
// entries itself), then the search. An empty search leaves the game's answer as it is.
inline bool keepEntry(bool gameKeeps, const Query& q, const Entry& e) {
    if (!gameKeeps) return false;
    if (q.empty()) return true;
    return matchFolded(q, haystackOf(e));
}

// The game's list built from fake data the way CGameFid::FilterGameFidsForDisplay uses the filter (unit tests):
// folder entries never go through the filter, file entries do. Returns the indices kept.
struct ListItem {
    bool folder = false;
    bool gameKeeps = true;
    Entry e;
};
inline std::vector<size_t> filterList(const std::vector<ListItem>& items, const Query& q) {
    std::vector<size_t> kept;
    for (size_t i = 0; i < items.size(); i++)
        if (items[i].folder || keepEntry(items[i].gameKeeps, q, items[i].e)) kept.push_back(i);
    return kept;
}

// ------------------------------------------------------------------ the order of the list

// The game sorts every list by name (CGameFid::sCompareNames: folders first, then the names without case). Newest:
// folders stay first and by name, files by their last write time, the newest first, the same time by name.
enum class Order { Name = 0, Newest = 1 };
inline Order orderFromSetting(int v) { return v == 1 ? Order::Newest : Order::Name; }
inline const char* orderText(Order o) { return o == Order::Newest ? "newest first" : "by name"; }

// nameCmp: the game's answer for the two entries; aTime/bTime: last write (0 = not known: such a file goes last).
inline int compareEntries(Order o, bool aFolder, bool bFolder, int nameCmp, uint64_t aTime, uint64_t bTime) {
    if (o == Order::Name || aFolder || bFolder) return nameCmp; // the game's rule for folders and for names
    if (aTime != bTime) return aTime > bTime ? -1 : 1;
    return nameCmp;
}

// ------------------------------------------------------------------ where the game draws its menu

// The menu's scene (measured 2026-12-17 on my 2560x1369 window, the layout log and the game's own picker): x from +1
// at the window's left edge to -1 at its right edge (mirrored), y from +0.75 at the top to -0.75 at the bottom,
// stretched over the whole window. A control's rectangle: its place (GetLocation, translation) plus its box (centre
// and half size at +0x94 and +0xa0, both relative to the place).
struct MenuRect {
    float x0 = 0, x1 = 0, y0 = 0, y1 = 0; // x0 < x1, y0 < y1 (menu units)
};
struct PixRect {
    float l = 0, t = 0, r = 0, b = 0; // window pixels
    float w() const { return r - l; }
    float h() const { return b - t; }
};

inline MenuRect controlRect(float placeX, float placeY, const float box[6]) {
    MenuRect m;
    m.x0 = placeX + box[0] - box[3];
    m.x1 = placeX + box[0] + box[3];
    m.y0 = placeY + box[1] - box[4];
    m.y1 = placeY + box[1] + box[4];
    return m;
}

inline PixRect menuToPixels(const MenuRect& m, float winW, float winH) {
    PixRect p;
    p.l = winW * 0.5f * (1.0f - m.x1);
    p.r = winW * 0.5f * (1.0f - m.x0);
    p.t = winH * 0.5f * (1.0f - m.y1 / 0.75f);
    p.b = winH * 0.5f * (1.0f - m.y0 / 0.75f);
    return p;
}

// The search bar in a list's orange title (replays and tracks, measured from my layout log and screenshots): the title
// row is as wide as the path row under it (QuadBgNavBar) and 0.0625 high under the top of FrameHeader. The field
// starts after the title's text and leaves room for the count at the right end; the game's title font is about 0.44
// of the title's height per letter, its text starts at most 0.75 of the height in. The order buttons: two round ones
// right of the field, or (tracks) one in the free round slot of the path row (the game's hidden Select all button).
struct BarInput {
    MenuRect header, navBar;     // FrameHeader (its top edge), QuadBgNavBar (its x range)
    int titleChars = 0;          // letters of the title's text, 0: not read (then startFrac)
    float startFrac = 0.24f;     // where the field may start without the text: share of the title's width
    bool slot = false;           // a free round slot in the path row for one order button
    MenuRect slotRect;
};

struct BarLayout {
    bool ok = false;
    PixRect title, field;
    int buttons = 0;             // 2: by name and newest in the title; 1: one switch in the path row's slot
    float btnX[2] = {0, 0}, btnY = 0, btnR = 0, btnRx = 0; // the buttons' vertical and horizontal radius: the menu is
                                                             // stretched to the window, the game's round buttons too
};

constexpr float kTitleLetter = 0.44f, kTitleIndent = 0.75f, kCountRoom = 2.4f; // in title heights

inline BarLayout barLayout(const BarInput& in, float winW, float winH) {
    BarLayout L;
    MenuRect tm;
    tm.x0 = in.navBar.x0;
    tm.x1 = in.navBar.x1;
    tm.y1 = in.header.y1;
    tm.y0 = in.header.y1 - 0.0625f;
    const PixRect tp = menuToPixels(tm, winW, winH);
    PixRect t;
    t.l = tp.l + tp.w() * 0.017f; // the orange bar sits a little inside the path row's quad
    t.r = tp.r - tp.w() * 0.009f;
    t.t = tp.t + tp.h() * 0.05f;
    t.b = tp.b - tp.h() * 0.12f;
    if (t.w() < 240.0f || t.h() < 14.0f || t.h() > t.w()) return L;
    L.title = t;
    const float h = t.h();
    const float aspect = 0.75f * winW / winH; // pixels per menu unit across / up
    const float textEnd = in.titleChars > 0 ? t.l + h * (kTitleIndent + kTitleLetter * static_cast<float>(in.titleChars))
                                            : t.l + t.w() * in.startFrac;
    const float start = textEnd + h * 0.3f, end = t.r - h * kCountRoom;
    L.field.t = t.t + h * 0.13f;
    L.field.b = t.b - h * 0.13f;
    L.field.l = start;
    L.btnY = (t.t + t.b) * 0.5f;
    if (in.slot) {
        const PixRect sp = menuToPixels(in.slotRect, winW, winH);
        L.buttons = 1;
        L.btnX[0] = (sp.l + sp.r) * 0.5f;
        L.btnY = (sp.t + sp.b) * 0.5f;
        L.btnR = sp.h() * 0.5f * 0.88f; // the game's disk fills about 0.88 of its square
        L.btnRx = sp.w() * 0.5f * 0.88f;
        L.field.r = end;
    } else {
        L.buttons = 2;
        L.btnR = h * 0.42f;
        L.btnRx = L.btnR * aspect;
        L.btnX[1] = end - L.btnRx;
        L.btnX[0] = L.btnX[1] - L.btnRx * 2.0f - h * 0.2f;
        L.field.r = L.btnX[0] - L.btnRx - h * 0.25f;
    }
    L.field.r = L.field.r < L.field.l + t.w() * 0.5f ? L.field.r : L.field.l + t.w() * 0.5f; // not wider than half the title
    if (!in.slot) {
        // the buttons right after the field
        const float shift = (L.btnX[0] - L.btnRx - h * 0.25f) - L.field.r;
        L.btnX[0] -= shift;
        L.btnX[1] -= shift;
    }
    L.ok = L.field.w() >= h * 3.5f;
    return L;
}

// Letters a label shows: format codes out, spaces at both ends out.
inline int visibleLetters(const wchar_t* s, size_t n) {
    const std::wstring t = stripCodes(s, n);
    size_t a = 0, b = t.size();
    while (a < b && t[a] == L' ') a++;
    while (b > a && t[b - 1] == L' ') b--;
    return static_cast<int>(b - a);
}

// ------------------------------------------------------------------ reading the game's objects

// Guarded reads of the game (browsersearch.cpp), fake memory in the tests.
class Mem {
public:
    virtual ~Mem() = default;
    virtual bool read32(uintptr_t addr, uint32_t* out) = 0;
    virtual bool readBytes(uintptr_t addr, size_t n, void* out) = 0;
};

constexpr uint32_t kMaxText = 1024; // longer strings are not names: not read

// CFastStringInt {u32 length, wchar_t* text}
inline bool readWide(Mem& m, uintptr_t str, std::wstring* out) {
    uint32_t len = 0, ptr = 0;
    if (!m.read32(str, &len) || len > kMaxText) return false;
    out->clear();
    if (!len) return true;
    if (!m.read32(str + 4, &ptr) || ptr < 0x10000) return false;
    out->resize(len);
    return m.readBytes(ptr, len * sizeof(wchar_t), &(*out)[0]);
}

// CFastString {u32 length, char* text} (UTF-8)
inline bool readUtf8(Mem& m, uintptr_t str, std::string* out) {
    uint32_t len = 0, ptr = 0;
    if (!m.read32(str, &len) || len > kMaxText) return false;
    out->clear();
    if (!len) return true;
    if (!m.read32(str + 4, &ptr) || ptr < 0x10000) return false;
    out->resize(len);
    return m.readBytes(ptr, len, &(*out)[0]);
}

// The name of a CMwId, read the way the game's lookup (kIdName) does it: ids with bit 30 or 31 set (not both) are
// names; index = id & 0x3fffffff, bucket = index >> 16, slot = index & 0xffff; the table (*nameTable) holds the text
// pool at +4 and the buckets {count, items} from +0xc, 8 bytes each; items[slot] is the name's offset in the pool.
inline bool idName(Mem& m, uintptr_t nameTable, uint32_t id, std::string* out) {
    const uint32_t kind = id & 0xc0000000u;
    if (kind != 0x40000000u && kind != 0x80000000u) return false;
    const uint32_t index = id & 0x3fffffffu, bucket = index >> 16, slot = index & 0xffffu;
    uint32_t table = 0, count = 0, items = 0, offset = 0, pool = 0;
    if (!m.read32(nameTable, &table) || table < 0x10000) return false;
    if (!m.read32(table + 0xc + bucket * 8, &count) || slot >= count) return false;
    if (!m.read32(table + 0x10 + bucket * 8, &items) || items < 0x10000) return false;
    if (!m.read32(items + slot * 4, &offset) || !m.read32(table + 4, &pool) || pool < 0x10000) return false;
    // in pieces: a name near the end of the pool must not make the read fail
    out->clear();
    for (uint32_t at = 0; at < 128; at += 16) {
        char buf[16];
        if (!m.readBytes(pool + offset + at, sizeof(buf), buf)) return false;
        const size_t n = strnlen(buf, sizeof(buf));
        out->append(buf, n);
        if (n < sizeof(buf)) return true;
    }
    out->clear();
    return false; // no end in sight: not a name
}

// Map names by uid from the game's track list (s_ChallengeInfos {count, items}), folded; for replays, whose info only
// holds the map's uid.
class MapNames {
public:
    void build(Mem& m, uintptr_t infos, uint32_t maxCount = 200000) {
        byUid_.clear();
        uint32_t count = 0, items = 0;
        if (!m.read32(infos, &count) || !m.read32(infos + 4, &items) || count > maxCount || (count && items < 0x10000)) return;
        std::vector<uint32_t> ptrs(count);
        if (count && !m.readBytes(items, count * 4u, ptrs.data())) return;
        std::wstring name;
        for (uint32_t info : ptrs) {
            uint32_t uid = 0, folder = 0;
            if (info < 0x10000 || !m.read32(info + 0x18, &folder) || folder || !m.read32(info + 0x38, &uid) || !uid) continue;
            if (readWide(m, info + 0x1c, &name)) byUid_[uid] = name;
        }
    }
    const std::wstring* find(uint32_t uid) const {
        auto it = byUid_.find(uid);
        return it == byUid_.end() ? nullptr : &it->second;
    }
    size_t size() const { return byUid_.size(); }

private:
    std::unordered_map<uint32_t, std::wstring> byUid_;
};

// The file name of an info's file (CSystemFidFile.FileName) without ".Replay.Gbx" / ".Challenge.Gbx".
inline bool readFileName(Mem& m, uintptr_t info, std::wstring* out) {
    uint32_t file = 0;
    out->clear();
    if (!m.read32(info + 0x14, &file) || file < 0x10000) return false;
    if (!readWide(m, file + 0x74, out)) return false;
    for (const wchar_t* ext : {L".replay.gbx", L".challenge.gbx", L".gbx"}) {
        const size_t n = wcslen(ext);
        if (out->size() > n && _wcsicmp(out->c_str() + out->size() - n, ext) == 0) {
            out->resize(out->size() - n);
            break;
        }
    }
    return true;
}

// CGameCtnReplayRecordInfo (offsets in browsersearch_sites.h).
inline bool readReplay(Mem& m, uintptr_t nameTable, const MapNames* maps, uintptr_t info, Entry* e) {
    *e = Entry();
    if (!readWide(m, info + 0x1c, &e->name)) return false;
    readFileName(m, info, &e->file);
    if (e->file == e->name) e->file.clear();
    readWide(m, info + 0x44, &e->nickname);
    std::string s;
    if (readUtf8(m, info + 0x4c, &s)) e->login = widen(s.data(), s.size());
    uint32_t v = 0;
    if (m.read32(info + 0x40, &v) && v > 0 && v < 0x7fffffffu) e->timeMs = static_cast<int32_t>(v);
    if (m.read32(info + 0x34, &v) && maps)
        if (const std::wstring* n = maps->find(v)) e->map = *n;
    if (m.read32(info + 0x3c, &v) && idName(m, nameTable, v, &s)) e->author = widen(s.data(), s.size());
    return true;
}

// CGameCtnChallengeInfo.
inline bool readMap(Mem& m, uintptr_t nameTable, uintptr_t info, Entry* e) {
    *e = Entry();
    if (!readWide(m, info + 0x1c, &e->name)) return false;
    readFileName(m, info, &e->file);
    std::string s;
    uint32_t v = 0;
    if (m.read32(info + 0x40, &v) && idName(m, nameTable, v, &s)) e->author = widen(s.data(), s.size());
    if (m.read32(info + 0x3c, &v) && idName(m, nameTable, v, &s)) e->collection = widen(s.data(), s.size());
    return true;
}

// ------------------------------------------------------------------ which list is on screen

enum class Kind { None, Maps, Replays };
constexpr const char* kReplayFrameName = "FrameViewReplay2"; // MenuReplay / MenuReplay_FilterAndRedraw

struct Screen {
    Kind kind = Kind::None;
    bool dialog = false;    // a dialog (or a second menu) is in front of the main menu
    bool mainShown = false; // the main menu is on screen
    bool loading = false;   // the game's loading screen covers it (the menu and its frame stay as they were)
    uintptr_t menus = 0, dialogs = 0, frame = 0;
    std::string frameName; // the shown frame's name ("" when it has none)
};

// CGameLoadProgress (CGameApp.LoadProgress, app+0x70): +0x2c is 0 without a loading screen, 1 while it loads
// (CGameCtnLoadProgress::Start: TMNF 0x72aab0, TMUF 0x72a970), 2 once it is done and still in front (0x6ef4f0, 0x6ef400);
// Stop (0x72a5b0, 0x72a470) sets 0 again, and Start does nothing before that. The game state can't say it: it is
// Loading too when a race was left for the list and its map is still set.
constexpr uint32_t kAppLoadProgress = 0x70;
constexpr uint32_t kLoadProgressState = 0x2c;

inline bool loadingScreen(Mem& m, uintptr_t app) {
    uint32_t progress = 0, state = 0;
    return m.read32(app + kAppLoadProgress, &progress) && progress >= 0x10000 && m.read32(progress + kLoadProgressState, &state) &&
           (state == 1 || state == 2);
}

// The list the search belongs to: on screen, with no dialog and no loading screen in front.
inline Kind listShown(const Screen& sc) { return sc.mainShown && !sc.dialog && !sc.loading ? sc.kind : Kind::None; }

// app: the CTrackMania object. The main menu (menus+0x788) has to be among the menus on screen (app+0xc8); its shown
// frame is the last of its frame stack (+0x98). The track browser is the frame menus+0x124 (set by MenuChooseChallenge),
// the replay list the frame named FrameViewReplay2 (a frame keeps its id at +0x18, CControlBase's MwGetId).
inline bool readScreen(Mem& m, uintptr_t app, uintptr_t nameTable, Screen* out) {
    *out = Screen();
    uint32_t menus = 0, dialogs = 0, main = 0, shownCount = 0, shownItems = 0, stackCount = 0, stackItems = 0, top = 0;
    if (!m.read32(app + 0x194, &menus) || menus < 0x10000 || !m.read32(menus + 0x788, &main) || main < 0x10000) return false;
    m.read32(app + 0x110, &dialogs);
    out->menus = menus;
    out->dialogs = dialogs;
    out->loading = loadingScreen(m, app);
    if (!m.read32(app + 0xc8, &shownCount) || !m.read32(app + 0xcc, &shownItems) || shownCount > 16) return false;
    for (uint32_t i = 0; i < shownCount; i++) {
        uint32_t menu = 0;
        if (m.read32(shownItems + i * 4, &menu) && menu == main) out->mainShown = true;
    }
    out->dialog = shownCount != 1;
    uint32_t dialogMenu = 0, dialogShown = 0;
    if (dialogs > 0x10000 && m.read32(dialogs + 0x70, &dialogMenu) && dialogMenu > 0x10000 && m.read32(dialogMenu + 0xb0, &dialogShown) && dialogShown)
        out->dialog = true;
    if (!out->mainShown) return true;
    if (!m.read32(main + 0x98, &stackCount) || !stackCount || stackCount > 64 || !m.read32(main + 0x9c, &stackItems) ||
        !m.read32(stackItems + (stackCount - 1) * 4, &top) || top < 0x10000)
        return true;
    out->frame = top;
    uint32_t id = 0;
    if (m.read32(top + 0x18, &id)) idName(m, nameTable, id, &out->frameName);
    uint32_t chooser = 0;
    if (m.read32(menus + 0x124, &chooser) && chooser == top) out->kind = Kind::Maps;
    else if (out->frameName == kReplayFrameName) out->kind = Kind::Replays;
    return true;
}

} // namespace bsearch
} // namespace horizon

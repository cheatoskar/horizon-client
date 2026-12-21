// Replay files (.Replay.Gbx): the map UID, the driver, the ghost's race time and its checkpoint times.
// Ported from TM Vibrant Shaders (src/misc/replay.cpp of the practice work, my own code): the GBX format as
// GBX.NET and the community docs describe it, LZO1X written from the format. Only the file is read.
#include "replayfile.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <string>
#endif
#include <cmath>
#include <cstdio>
#include <cstring>

namespace ck {
namespace {

constexpr uint32_t kReplayClass = 0x03093000;     // CGameCtnReplayRecord
constexpr uint32_t kReplayClassOld = 0x2407E000;  // the same class under its old id (older replays, e.g. TMX records of Nadeo maps); its chunks use the new ids
// The autosaves of ESWC, Sunrise and Original (and TMX records uploaded from them) carry 0x2403F000 as their class: the same
// header and body chunks. They were "not a replay" before (2026-11-26, TM Original Autosaves).
constexpr uint32_t kReplayClassAutosave = 0x2403F000;
constexpr uint32_t kHeaderReplay = 0x03093000;    // version, map ident (UID, environment, author), time, nickname
constexpr uint32_t kHeaderXml = 0x03093001;       // the replay's XML (<challenge uid=...>)
constexpr uint32_t kGhostRaceTime = 0x03092005;   // u32 race time (ms)
constexpr uint32_t kGhostCheckpoints = 0x0309200B; // u32 count, count x (u32 time, u32 stunt score)
// ESWC, Sunrise and Original write the same chunks under the old class ids (replay 0x2403F, ghost 0x2401B), with the
// same layout: every TMX record of nations.tm-exchange.com (Nadeo and community maps, checked 2026-11-13) has header
// chunks 0x2403F000 / 0x2403F001, and the ghost's body chunks are 0x2401B005 / 0x2401B00B (tm-re eswc ghosts.py).
constexpr uint32_t kHeaderReplayOld = 0x2403F000;
constexpr uint32_t kHeaderXmlOld = 0x2403F001;
constexpr uint32_t kGhostRaceTimeOld = 0x2401B005;
constexpr uint32_t kGhostCheckpointsOld = 0x2401B00B;
constexpr uint32_t kSkip = 0x534B4950;            // "PIKS": a skippable chunk (its size follows)
constexpr size_t kMaxBody = 64u << 20;            // a replay with an embedded map is a few MB at most

// A bounded little-endian reader.
struct Reader {
    const unsigned char* p;
    size_t size, at = 0;
    bool ok = true;
    Reader(const unsigned char* data, size_t n) : p(data), size(n) {}
    bool has(size_t n) const { return ok && at <= size && size - at >= n; }
    uint32_t u32() {
        if (!has(4)) {
            ok = false;
            return 0;
        }
        uint32_t v;
        memcpy(&v, p + at, 4);
        at += 4;
        return v;
    }
    uint8_t u8() {
        if (!has(1)) {
            ok = false;
            return 0;
        }
        return p[at++];
    }
    std::string string() {
        const uint32_t n = u32();
        if (!has(n) || n > (1u << 20)) {
            ok = false;
            return std::string();
        }
        std::string s(reinterpret_cast<const char*>(p + at), n);
        at += n;
        return s;
    }
    void skip(size_t n) {
        if (!has(n)) ok = false;
        else at += n;
    }
};

// Lookback strings (CMwId in a file): the first one of a chunk is preceded by the version (3);
// each is 0xFFFFFFFF (empty), a new string (bit 30 or 31 set, no index), an index into the strings
// read so far (1-based, with those bits), or a plain number (a predefined collection).
struct Lookback {
    bool versionRead = false;
    std::vector<std::string> seen;
    bool read(Reader& r, std::string& out) {
        if (!versionRead) {
            versionRead = true;
            const uint32_t version = r.u32();
            if (version < 2 || version > 3) return false;
        }
        const uint32_t v = r.u32();
        if (!r.ok) return false;
        out.clear();
        if (v == 0xFFFFFFFFu) return true;
        if ((v & 0xC0000000u) && !(v & 0x3FFFFFFFu)) {
            out = r.string();
            seen.push_back(out);
            return r.ok;
        }
        if (!(v & 0xC0000000u)) {
            char number[16];
            snprintf(number, sizeof(number), "#%u", v);
            out = number;
            return true;
        }
        const uint32_t index = v & 0x3FFFFFFFu;
        if (index == 0 || index > seen.size()) return false;
        out = seen[index - 1];
        return true;
    }
};

// <header ...><challenge uid="..."/>: the map's UID, should the binary header lack it.
std::string xmlAttribute(const std::string& xml, const char* element, const char* name) {
    const size_t e = xml.find(std::string("<") + element);
    if (e == std::string::npos) return std::string();
    const std::string key = std::string(" ") + name + "=\"";
    const size_t a = xml.find(key, e);
    const size_t close = xml.find('>', e);
    if (a == std::string::npos || (close != std::string::npos && a > close)) return std::string();
    const size_t start = a + key.size(), end = xml.find('"', start);
    return end == std::string::npos ? std::string() : xml.substr(start, end - start);
}

bool parseHeaderChunks(const unsigned char* data, size_t size, Replay& out, std::string& error) {
    Reader r(data, size);
    const uint32_t count = r.u32();
    if (!r.ok || count > 64) {
        error = "bad header chunk table";
        return false;
    }
    struct Entry {
        uint32_t id, size;
    };
    std::vector<Entry> entries;
    for (uint32_t i = 0; i < count; i++) {
        Entry e;
        e.id = r.u32();
        e.size = r.u32() & 0x7FFFFFFFu; // bit 31: "heavy" (skipped by quick readers)
        entries.push_back(e);
    }
    if (!r.ok) {
        error = "bad header chunk table";
        return false;
    }
    for (const Entry& e : entries) {
        if (!r.has(e.size)) {
            error = "header chunk past its end";
            return false;
        }
        Reader c(data + r.at, e.size);
        if (e.id == kHeaderReplay || e.id == kHeaderReplayOld) {
            const uint32_t version = c.u32();
            if (version >= 2) {
                Lookback ids;
                std::string uid, collection, author;
                if (ids.read(c, uid) && ids.read(c, collection) && ids.read(c, author)) out.mapUid = uid;
                const uint32_t time = c.u32();
                if (c.ok && out.raceTime < 0 && time != 0xFFFFFFFFu) out.raceTime = static_cast<int>(time);
                std::string nickname = c.string();
                if (nickname.compare(0, 3, "\xEF\xBB\xBF") == 0) nickname.erase(0, 3); // some TMX records start with a BOM
                if (c.ok) out.driver = nickname;
            }
        } else if (e.id == kHeaderXml || e.id == kHeaderXmlOld) {
            const std::string xml = c.string();
            if (c.ok && out.mapUid.empty()) out.mapUid = xmlAttribute(xml, "challenge", "uid");
        }
        r.at += e.size;
    }
    if (out.mapUid.empty()) {
        error = "no map UID in the header";
        return false;
    }
    return true;
}

uint32_t at32(const std::vector<unsigned char>& b, size_t i) {
    uint32_t v;
    memcpy(&v, b.data() + i, 4);
    return v;
}

// The first skippable chunk `id` in the body: its data (after "PIKS" and the size).
bool findSkippable(const std::vector<unsigned char>& body, uint32_t id, size_t& start, size_t& size) {
    for (size_t i = 0; i + 12 <= body.size(); i++) {
        if (at32(body, i) != id || at32(body, i + 4) != kSkip) continue;
        const uint32_t n = at32(body, i + 8);
        if (n > body.size() - (i + 12)) continue;
        start = i + 12;
        size = n;
        return true;
    }
    return false;
}

} // namespace

bool parseReplay(const std::vector<unsigned char>& file, bool body, Replay& out, std::string& error) {
    out = Replay();
    Reader r(file.data(), file.size());
    if (file.size() < 9 || memcmp(file.data(), "GBX", 3) != 0) {
        error = "not a GBX file";
        return false;
    }
    r.at = 3;
    const unsigned version = r.u8() | (r.u8() << 8);
    if (version < 6) {
        error = "GBX version " + std::to_string(version) + " (only 6)";
        return false;
    }
    const uint8_t format = r.u8(), refs = r.u8(), compression = r.u8(), extra = r.u8();
    (void)refs;
    (void)extra;
    if (format != 'B') {
        error = "not a binary GBX";
        return false;
    }
    const uint32_t classId = r.u32();
    if (classId != kReplayClass && classId != kReplayClassOld && classId != kReplayClassAutosave) {
        char text[64];
        snprintf(text, sizeof(text), "not a replay (class %08X)", classId);
        error = text;
        return false;
    }
    const uint32_t userSize = r.u32();
    if (!r.has(userSize) || userSize == 0) {
        error = "no header";
        return false;
    }
    if (!parseHeaderChunks(file.data() + r.at, userSize, out, error)) return false;
    r.at += userSize;
    if (!body) return true;
    r.u32(); // nodes
    const uint32_t external = r.u32();
    if (!r.ok || external != 0) {
        error = external ? "the replay refers to other files" : "truncated";
        return false;
    }
    std::vector<unsigned char> data;
    if (compression == 'C') {
        const uint32_t size = r.u32(), packed = r.u32();
        if (!r.has(packed) || size == 0 || size > kMaxBody) {
            error = "body sizes not as expected";
            return false;
        }
        data.resize(size);
        if (!lzoDecompress(file.data() + r.at, packed, data.data(), size)) {
            error = "body doesn't decompress";
            return false;
        }
    } else {
        data.assign(file.begin() + r.at, file.end());
    }
    size_t at = 0, n = 0;
    if ((findSkippable(data, kGhostRaceTime, at, n) || findSkippable(data, kGhostRaceTimeOld, at, n)) && n >= 4)
        out.raceTime = static_cast<int>(at32(data, at));
    if ((findSkippable(data, kGhostCheckpoints, at, n) || findSkippable(data, kGhostCheckpointsOld, at, n)) && n >= 4) {
        const uint32_t count = at32(data, at);
        if (count <= 1024 && 4 + static_cast<size_t>(count) * 8 <= n) {
            for (uint32_t i = 0; i < count; i++) out.checkpoints.push_back(static_cast<int>(at32(data, at + 4 + i * 8)));
        }
    }
    if (out.checkpoints.empty()) {
        error = "no checkpoint times in the replay";
        return false;
    }
    // Older replays can hold a run that never finished (times -1) or times of two ghosts that don't
    // belong together: only a finished run whose last checkpoint is its race time counts.
    bool rising = out.raceTime > 0;
    for (size_t i = 0; i < out.checkpoints.size() && rising; i++) rising = out.checkpoints[i] > (i ? out.checkpoints[i - 1] : 0);
    if (!rising || out.checkpoints.back() != out.raceTime) {
        error = "not a finished run";
        out.checkpoints.clear();
        return false;
    }
    return true;
}

#ifdef _WIN32
bool readFile(const std::wstring& path, size_t limit, std::vector<unsigned char>& data, std::string& error) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        error = "can't open the file";
        return false;
    }
    LARGE_INTEGER size{};
    GetFileSizeEx(f, &size);
    if (size.QuadPart <= 0 || size.QuadPart > static_cast<LONGLONG>(kMaxBody)) {
        CloseHandle(f);
        error = "file size not as expected";
        return false;
    }
    const size_t n = static_cast<size_t>(size.QuadPart) < limit ? static_cast<size_t>(size.QuadPart) : limit;
    data.resize(n);
    DWORD read = 0;
    const bool ok = ReadFile(f, data.data(), static_cast<DWORD>(n), &read, nullptr) && read == n;
    CloseHandle(f);
    if (!ok) error = "can't read the file";
    return ok;
}

#else
// OpenTMF on Linux/Android: the same with stdio; the path's backslashes become '/', wide chars UTF-8.
bool readFile(const std::wstring& path, size_t limit, std::vector<unsigned char>& data, std::string& error) {
    std::string p;
    for (wchar_t c : path) {
        const unsigned u = static_cast<unsigned>(c == L'\\' ? L'/' : c);
        if (u < 0x80) p += static_cast<char>(u);
        else if (u < 0x800) { p += static_cast<char>(0xC0 | (u >> 6)); p += static_cast<char>(0x80 | (u & 0x3F)); }
        else if (u < 0x10000) { p += static_cast<char>(0xE0 | (u >> 12)); p += static_cast<char>(0x80 | ((u >> 6) & 0x3F)); p += static_cast<char>(0x80 | (u & 0x3F)); }
        else { p += static_cast<char>(0xF0 | (u >> 18)); p += static_cast<char>(0x80 | ((u >> 12) & 0x3F)); p += static_cast<char>(0x80 | ((u >> 6) & 0x3F)); p += static_cast<char>(0x80 | (u & 0x3F)); }
    }
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) {
        error = "can't open the file";
        return false;
    }
    long size = -1;
    if (fseek(f, 0, SEEK_END) == 0) size = ftell(f);
    if (size <= 0 || static_cast<unsigned long>(size) > kMaxBody || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        error = "file size not as expected";
        return false;
    }
    const size_t n = static_cast<size_t>(size) < limit ? static_cast<size_t>(size) : limit;
    data.resize(n);
    const bool ok = fread(data.data(), 1, n, f) == n;
    fclose(f);
    if (!ok) error = "can't read the file";
    return ok;
}
#endif

bool readReplayHeader(const std::wstring& path, Replay& out, std::string& error) {
    std::vector<unsigned char> data;
    // The header is a few hundred bytes (the XML, no thumbnail in replays).
    if (!readFile(path, 16 * 1024, data, error)) return false;
    return parseReplay(data, false, out, error);
}

bool readReplay(const std::wstring& path, Replay& out, std::string& error) {
    std::vector<unsigned char> data;
    if (!readFile(path, kMaxBody, data, error)) return false;
    return parseReplay(data, true, out, error);
}

// LZO1X, the decompressor alone (written from the format: literal runs and matches, each
// match's last two bits the count of literals after it).
bool lzoDecompress(const unsigned char* in, size_t inSize, unsigned char* out, size_t size) {
    const unsigned char* ip = in;
    const unsigned char* const end = in + inSize;
    unsigned char* op = out;
    unsigned char* const outEnd = out + size;
    size_t t = 0;
    const unsigned char* m = nullptr;
#define NEED_IN(n) \
    if (static_cast<size_t>(end - ip) < static_cast<size_t>(n)) return false
#define NEED_OUT(n) \
    if (static_cast<size_t>(outEnd - op) < static_cast<size_t>(n)) return false
#define LONG_COUNT(base)          \
    do {                          \
        while (true) {            \
            NEED_IN(1);           \
            if (*ip != 0) break;  \
            t += 255;             \
            ip++;                 \
            if (t > size) return false; \
        }                         \
        t += (base) + *ip++;      \
    } while (0)
#define COPY_LITERALS(n)               \
    do {                               \
        NEED_IN(n);                    \
        NEED_OUT(n);                   \
        memcpy(op, ip, n);             \
        op += (n);                     \
        ip += (n);                     \
    } while (0)
#define COPY_MATCH(n)                                    \
    do {                                                 \
        if (m < out || m >= op) return false;            \
        NEED_OUT(n);                                     \
        for (size_t k = 0; k < (n); k++) *op++ = *m++;   \
    } while (0)

    NEED_IN(1);
    enum { kLoop, kFirstLiteralRun, kMatch, kMatchNext } state = kLoop;
    if (*ip > 17) {
        t = *ip++ - 17u;
        if (t < 4) {
            state = kMatchNext;
        } else {
            COPY_LITERALS(t);
            state = kFirstLiteralRun;
        }
    }
    while (true) {
        switch (state) {
        case kLoop:
            NEED_IN(1);
            t = *ip++;
            if (t >= 16) {
                state = kMatch;
                break;
            }
            if (t == 0) LONG_COUNT(15);
            COPY_LITERALS(t + 3);
            state = kFirstLiteralRun;
            break;
        case kFirstLiteralRun:
            NEED_IN(1);
            t = *ip++;
            if (t >= 16) {
                state = kMatch;
                break;
            }
            NEED_IN(1);
            m = op - (1 + 0x0800) - (t >> 2) - (static_cast<size_t>(*ip++) << 2);
            COPY_MATCH(3);
            t = ip[-2] & 3;
            if (t == 0) state = kLoop;
            else state = kMatchNext;
            break;
        case kMatch:
            if (t >= 64) {
                NEED_IN(1);
                m = op - 1 - ((t >> 2) & 7) - (static_cast<size_t>(*ip++) << 3);
                t = (t >> 5) - 1;
                COPY_MATCH(t + 2);
            } else if (t >= 32) {
                t &= 31;
                if (t == 0) LONG_COUNT(31);
                NEED_IN(2);
                m = op - 1 - ((ip[0] >> 2) + (static_cast<size_t>(ip[1]) << 6));
                ip += 2;
                COPY_MATCH(t + 2);
            } else if (t >= 16) {
                const size_t high = (t & 8) << 11;
                t &= 7;
                if (t == 0) LONG_COUNT(7);
                NEED_IN(2);
                const size_t distance = high + (ip[0] >> 2) + (static_cast<size_t>(ip[1]) << 6);
                ip += 2;
                if (distance == 0) return op == outEnd; // the end marker
                m = op - distance - 0x4000;
                COPY_MATCH(t + 2);
            } else {
                NEED_IN(1);
                m = op - 1 - (t >> 2) - (static_cast<size_t>(*ip++) << 2);
                COPY_MATCH(2);
            }
            t = ip[-2] & 3;
            state = t == 0 ? kLoop : kMatchNext;
            break;
        case kMatchNext:
            COPY_LITERALS(t);
            NEED_IN(1);
            t = *ip++;
            state = kMatch;
            break;
        }
    }
#undef NEED_IN
#undef NEED_OUT
#undef LONG_COUNT
#undef COPY_LITERALS
#undef COPY_MATCH
}

} // namespace ck

#pragma once
// Track and replay header index for TMNF/TMUF (host setting TrackIndex): the pure part, unit-tested without a game
// (tests/unit_tests.cpp). The hooks that use it are in trackindex.cpp; what the game does is written there.
//
// The index keeps, per file under <user folder>\Tracks\, the header data the GAME itself read from that file the last
// time (CSystemFid +0x64 class id, +0x68 header user data block), keyed by the full path and checked against the file's
// size and last write time. Nothing here parses GBX: the bytes are the game's own result for that exact file, so an
// info the game builds from them is the same info it builds after reading the file.
//
// On disk: one file (<data>\track-index\headers.bin), a 16-byte head and then records appended one after the other.
// A record is never changed in place; a newer record for the same path wins when the file is read again. Every record
// carries a CRC-32, so a torn write at a crash only loses the records from that point (the file is cut there).
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace horizon {
namespace tindex {

// ------------------------------------------------------------------ the setting
// host.json "TrackIndex": 0 off, 1 on, 2 measure only. On by default since 0.4.2: a missing key (a new install, or a
// host.json from 0.4.1 or older) means on; a 0 I set stays off; any other value counts as off.
constexpr int kSettingDefault = 1;
inline int modeFromSetting(int value) { return value == 1 || value == 2 ? value : 0; }
// The mode for this start: safe mode (Shift held at the start) keeps it off like every other change to the game.
inline int modeForStart(int setting, bool safeMode) { return safeMode ? 0 : modeFromSetting(setting); }

// ------------------------------------------------------------------ small helpers

struct Stat {
    uint64_t size = 0;
    uint64_t mtime = 0; // FILETIME of the last write, 100 ns units
    bool operator==(const Stat& o) const { return size == o.size && mtime == o.mtime; }
};

// Size and last write time of a file (not a folder). Reads only the file's metadata: no open, no read.
inline bool statPath(const wchar_t* path, Stat* out) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &a)) return false;
    if (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
    out->size = (static_cast<uint64_t>(a.nFileSizeHigh) << 32) | a.nFileSizeLow;
    out->mtime = (static_cast<uint64_t>(a.ftLastWriteTime.dwHighDateTime) << 32) | a.ftLastWriteTime.dwLowDateTime;
    return true;
}

inline uint64_t nowFiletime() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

// Windows paths compare without case: the key is the lower-case path (invariant locale, like NTFS for these names).
inline std::wstring lowerPath(const std::wstring& p) {
    std::wstring out(p);
    if (!out.empty()) {
        const int n = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, p.c_str(), static_cast<int>(p.size()), &out[0],
                                    static_cast<int>(out.size()), nullptr, nullptr, 0);
        if (n != static_cast<int>(p.size()))
            for (wchar_t& c : out) c = (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c + 32) : c;
    }
    for (wchar_t& c : out)
        if (c == L'/') c = L'\\';
    return out;
}

inline uint64_t fnv1a64(const void* data, size_t n) {
    const auto* p = static_cast<const uint8_t*>(data);
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

struct Crc32Table {
    uint32_t t[256];
    Crc32Table() {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
    }
};

inline uint32_t crc32(const void* data, size_t n, uint32_t crc = 0) {
    static const Crc32Table table; // built once, thread-safe (the index file is read on another thread)
    const auto* p = static_cast<const uint8_t*>(data);
    crc = ~crc;
    for (size_t i = 0; i < n; i++) crc = table.t[(crc ^ p[i]) & 0xff] ^ (crc >> 8);
    return ~crc;
}

// True when path (any case) lies in folder (with trailing backslash) and ends with ".gbx".
inline bool indexable(const std::wstring& lowerFull, const std::wstring& lowerFolder) {
    if (lowerFolder.empty() || lowerFull.size() <= lowerFolder.size() + 4) return false;
    if (lowerFull.compare(0, lowerFolder.size(), lowerFolder) != 0) return false;
    return lowerFull.compare(lowerFull.size() - 4, 4, L".gbx") == 0;
}

// ------------------------------------------------------------------ the game's header user data block

// CSystemFid +0x68 when > 1 (0 = not loaded, 1 = loaded, the file has none): one heap block
//   u32 count; count x { u32 chunk id; u32 size }; then the data of every chunk whose size has bit 31 clear.
// A size with bit 31 set is a chunk the game leaves on disk (not in the block). The block's length is what the game's
// own CSystemFid::HeaderUserData_DumpToCache reports: 4 + 8 * count + the sizes without bit 31 (ComputeDataSizeTotalInMem).
constexpr uint32_t kMaxChunks = 256;
constexpr uint32_t kMaxBlock = 256 * 1024; // the largest header in my folder was 138 KB (an "other" file); maps <= 33 KB

// head: the first 4 + 8 * count bytes (or fewer if not readable); returns 0 when it does not look like a block.
inline uint32_t blockSize(const uint8_t* head, size_t headLen) {
    if (headLen < 4) return 0;
    uint32_t count;
    memcpy(&count, head, 4);
    if (count == 0 || count > kMaxChunks || headLen < 4 + 8ull * count) return 0;
    uint64_t total = 4 + 8ull * count;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t size;
        memcpy(&size, head + 4 + 8 * i + 4, 4);
        if (!(size & 0x80000000u)) total += size;
        if (total > kMaxBlock) return 0;
    }
    return static_cast<uint32_t>(total);
}

// ------------------------------------------------------------------ path of a CSystemFidFile from game memory

struct Mem {
    virtual ~Mem() = default;
    virtual bool read32(uintptr_t addr, uint32_t* out) = 0;
    virtual bool readWide(uintptr_t addr, uint32_t len, wchar_t* out) = 0;
};

// Offsets and the two folder classes (method table addresses after relocation). TMNF 2.11.26 / TMLoader 2.12.0:
// CSystemFidFile::GetFullName (0x42b590) = parent's full name (+0x14, a CSystemFids, its method +0x98) + FileName
// {u32 length, wchar_t* text} at +0x74. CSystemFidsFolder::GetFullName (0x42a6c0) = parent's full name +
// ConcatDirectory(DirName at +0x40), which appends a backslash when DirName has none. CSystemFidsDrive::GetFullName
// (0x431aa0, real path) = "" + ConcatDirectory(DirName at +0x40): the drive's DirName is the absolute root.
struct FidLayout {
    uint32_t parent = 0x14;
    uint32_t fileName = 0x74;
    uint32_t dirName = 0x40;
    uintptr_t vtFolder = 0; // CSystemFidsFolder method table
    uintptr_t vtDrive = 0;  // CSystemFidsDrive method table
};

inline bool readName(Mem& m, uintptr_t at, std::wstring* out) {
    uint32_t len = 0, ptr = 0;
    if (!m.read32(at, &len) || !m.read32(at + 4, &ptr)) return false;
    if (len == 0 || len > 260 || ptr < 0x10000) return false;
    wchar_t buf[261];
    if (!m.readWide(ptr, len, buf)) return false;
    for (uint32_t i = 0; i < len; i++)
        if (buf[i] == 0) return false;
    out->assign(buf, len);
    return true;
}

// The file's full path as the game's GetFullName(name, 0, 0) builds it, from reads only. False when any step is not
// what the table says (another kind of folder in the chain, an empty or long name, a loop): the caller then leaves the
// file to the game.
inline bool fidPath(Mem& m, const FidLayout& L, uintptr_t fid, std::wstring* out) {
    std::wstring file;
    if (!readName(m, fid + L.fileName, &file)) return false;
    std::vector<std::wstring> dirs;
    uint32_t node = 0;
    if (!m.read32(fid + L.parent, &node)) return false;
    bool drive = false;
    for (int depth = 0; depth < 32 && node; depth++) {
        uint32_t vt = 0;
        if (!m.read32(node, &vt)) return false;
        if (vt != L.vtFolder && vt != L.vtDrive) return false;
        std::wstring d;
        if (!readName(m, node + L.dirName, &d)) return false;
        dirs.push_back(d);
        if (vt == L.vtDrive) {
            drive = true;
            break;
        }
        if (!m.read32(node + L.parent, &node)) return false;
    }
    if (!drive) return false;
    std::wstring p;
    for (size_t i = dirs.size(); i-- > 0;) {
        p += dirs[i];
        if (p.empty() || p.back() != L'\\') p += L'\\';
    }
    p += file;
    if (p.size() > 1024 || p.size() < 4 || p[1] != L':') return false; // an absolute drive path, nothing else
    *out = p;
    return true;
}

// ------------------------------------------------------------------ the store

constexpr uint32_t kFileMagic = 0x49545a48;   // "HZTI"
constexpr uint32_t kFileVersion = 1;
constexpr uint32_t kRecordMagic = 0x31525a48; // "HZR1"
constexpr uint32_t kNoData = 0xffffffffu;     // the file has no header user data (+0x68 = 1)
constexpr uint64_t kMaxFile = 512ull * 1024 * 1024;

// Record: u32 magic, u32 total length, u32 CRC-32 of everything after it, u16 path length, u16 0, path (UTF-16),
// u64 size, u64 last write, u32 class id, u32 data length (kNoData = none), data.
inline std::string makeRecord(const std::wstring& path, const Stat& st, uint32_t classId, const uint8_t* data, uint32_t dataLen) {
    const uint32_t n = dataLen == kNoData ? 0 : dataLen;
    const uint32_t total = 16 + static_cast<uint32_t>(path.size()) * 2 + 24 + n;
    std::string r(total, '\0');
    char* p = &r[0];
    auto put32 = [&](size_t at, uint32_t v) { memcpy(p + at, &v, 4); };
    auto put64 = [&](size_t at, uint64_t v) { memcpy(p + at, &v, 8); };
    put32(0, kRecordMagic);
    put32(4, total);
    const uint16_t plen = static_cast<uint16_t>(path.size());
    memcpy(p + 12, &plen, 2);
    memcpy(p + 16, path.data(), path.size() * 2);
    size_t at = 16 + path.size() * 2;
    put64(at, st.size);
    put64(at + 8, st.mtime);
    put32(at + 16, classId);
    put32(at + 20, dataLen);
    if (n) memcpy(p + at + 24, data, n);
    put32(8, crc32(p + 12, total - 12));
    return r;
}

struct Record {
    std::wstring path;
    Stat st;
    uint32_t classId = 0;
    uint32_t dataLen = 0; // kNoData = none
    const uint8_t* data = nullptr; // points into the parsed buffer
};

// Parses one record at buf[0..avail); returns its length, 0 when it is not a whole, valid record.
inline uint32_t parseRecord(const uint8_t* buf, size_t avail, Record* out) {
    if (avail < 16 + 24) return 0;
    uint32_t magic, total, crc;
    memcpy(&magic, buf, 4);
    memcpy(&total, buf + 4, 4);
    memcpy(&crc, buf + 8, 4);
    if (magic != kRecordMagic || total < 16 + 24 || total > avail || total > 16 + 2048 + 24 + kMaxBlock) return 0;
    uint16_t plen;
    memcpy(&plen, buf + 12, 2);
    if (plen == 0 || plen > 1024 || 16u + plen * 2u + 24u > total) return 0;
    if (crc32(buf + 12, total - 12) != crc) return 0;
    const size_t at = 16 + plen * 2u;
    Record r;
    r.path.assign(reinterpret_cast<const wchar_t*>(buf + 16), plen);
    memcpy(&r.st.size, buf + at, 8);
    memcpy(&r.st.mtime, buf + at + 8, 8);
    memcpy(&r.classId, buf + at + 16, 4);
    memcpy(&r.dataLen, buf + at + 20, 4);
    const uint32_t n = r.dataLen == kNoData ? 0 : r.dataLen;
    if (at + 24 + n != total) return 0;
    r.data = n ? buf + at + 24 : nullptr;
    if (out) *out = r;
    return total;
}

// Whether a file still exists (the host: GetFileAttributesW). Used once at open, on the background thread.
using ExistsFn = bool (*)(const std::wstring& path);

class Store {
public:
    struct Meta {
        Stat st;
        uint64_t off = 0; // record offset in the file
        uint32_t len = 0; // record length
    };
    enum class Look { Miss, Changed, Hit };

    Store() { InitializeSRWLock(&lock_); }
    ~Store() { close(); }

    // Opens (or makes) the file; reads every record; cuts a torn tail; rewrites the file without the replaced records
    // when they are most of it. codeId: the game code the bytes come from (another code = start empty).
    // exists (optional): records of files that are gone (deleted, moved, renamed) are dropped and count as replaced,
    // so the rewrite also leaves them out.
    bool open(const std::wstring& file, uint32_t codeId, std::string* log, ExistsFn exists = nullptr) {
        AcquireSRWLockExclusive(&lock_);
        full_ = false;
        const bool ok = openLocked(file, codeId, log, true, exists);
        ReleaseSRWLockExclusive(&lock_);
        return ok;
    }

    void close() {
        AcquireSRWLockExclusive(&lock_);
        if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
        h_ = INVALID_HANDLE_VALUE;
        map_.clear();
        ReleaseSRWLockExclusive(&lock_);
    }

    bool isOpen() const { return h_ != INVALID_HANDLE_VALUE; }

    // Hit: the file at path has this size and last write time, and the record says so; classId / data filled
    // (noData: the file has no header user data). Changed: the path is known with another size or time.
    Look lookup(const std::wstring& path, const Stat& st, uint32_t* classId, std::string* data, bool* noData) {
        const std::wstring lp = lowerPath(path);
        const uint64_t key = fnv1a64(lp.data(), lp.size() * 2);
        Meta m;
        AcquireSRWLockShared(&lock_);
        auto it = map_.find(key);
        const bool found = it != map_.end() && h_ != INVALID_HANDLE_VALUE;
        if (found) m = it->second;
        ReleaseSRWLockShared(&lock_);
        if (!found) return Look::Miss;
        if (!(m.st == st)) return Look::Changed;
        std::string buf(m.len, '\0');
        if (!readAt(m.off, &buf[0], m.len)) return Look::Miss;
        Record r;
        if (parseRecord(reinterpret_cast<const uint8_t*>(buf.data()), buf.size(), &r) != m.len) return Look::Miss;
        if (lowerPath(r.path) != lp || !(r.st == st)) return Look::Miss; // another path with the same key, or a stale map
        *classId = r.classId;
        *noData = r.dataLen == kNoData;
        if (r.dataLen == kNoData) data->clear();
        else data->assign(reinterpret_cast<const char*>(r.data), r.dataLen);
        return Look::Hit;
    }

    // Appends a record (replaces the path's earlier one). dataLen kNoData: the file has no header user data.
    bool put(const std::wstring& path, const Stat& st, uint32_t classId, const uint8_t* data, uint32_t dataLen) {
        if (dataLen != kNoData && (dataLen > kMaxBlock || !data)) return false;
        const std::wstring lp = lowerPath(path);
        const uint64_t key = fnv1a64(lp.data(), lp.size() * 2);
        const std::string rec = makeRecord(path, st, classId, data, dataLen);
        AcquireSRWLockExclusive(&lock_);
        bool ok = h_ != INVALID_HANDLE_VALUE && end_ + rec.size() < maxBytes_;
        if (h_ != INVALID_HANDLE_VALUE && !ok) full_ = true; // at the size limit: nothing more is stored this start
        if (ok) {
            ok = writeAt(end_, rec.data(), static_cast<uint32_t>(rec.size()));
            if (ok) {
                auto it = map_.find(key);
                if (it != map_.end()) dead_ += it->second.len;
                Meta m;
                m.st = st;
                m.off = end_;
                m.len = static_cast<uint32_t>(rec.size());
                map_[key] = m;
                end_ += rec.size();
            }
        }
        ReleaseSRWLockExclusive(&lock_);
        return ok;
    }

    size_t count() {
        AcquireSRWLockShared(&lock_);
        const size_t n = map_.size();
        ReleaseSRWLockShared(&lock_);
        return n;
    }
    uint64_t fileBytes() const { return end_; }
    uint64_t deadBytes() const { return dead_; }
    // A put failed because the file reached its size limit (reset at open).
    bool full() const { return full_; }
    // Tests: a smaller size limit and rewrite threshold than the real 512 MB / 16 MB.
    void setLimits(uint64_t maxBytes, uint64_t rewriteMin) {
        maxBytes_ = maxBytes;
        rewriteMin_ = rewriteMin;
    }

private:
    bool readAt(uint64_t off, void* out, uint32_t n) {
        OVERLAPPED o = {};
        o.Offset = static_cast<DWORD>(off);
        o.OffsetHigh = static_cast<DWORD>(off >> 32);
        DWORD got = 0;
        return ReadFile(h_, out, n, &got, &o) && got == n;
    }
    bool writeAt(uint64_t off, const void* in, uint32_t n) {
        OVERLAPPED o = {};
        o.Offset = static_cast<DWORD>(off);
        o.OffsetHigh = static_cast<DWORD>(off >> 32);
        DWORD put = 0;
        return WriteFile(h_, in, n, &put, &o) && put == n;
    }

    static void note(std::string* log, const char* text) {
        if (!log) return;
        if (!log->empty()) *log += "; ";
        *log += text;
    }

    bool openLocked(const std::wstring& file, uint32_t codeId, std::string* log, bool mayCompact, ExistsFn exists = nullptr) {
        if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
        map_.clear();
        end_ = dead_ = 0;
        // no write sharing: a second game on the same data folder gets no index (two writers would mix records)
        h_ = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h_ == INVALID_HANDLE_VALUE) {
            note(log, GetLastError() == ERROR_SHARING_VIOLATION ? "index file in use by another game" : "index file cannot be opened");
            return false;
        }
        LARGE_INTEGER size = {};
        GetFileSizeEx(h_, &size);
        uint32_t head[4] = {kFileMagic, kFileVersion, codeId, 0};
        bool fresh = size.QuadPart < 16 || static_cast<uint64_t>(size.QuadPart) > kMaxFile;
        if (!fresh) {
            uint32_t have[4] = {};
            if (!readAt(0, have, 16) || have[0] != kFileMagic || have[1] != kFileVersion || have[2] != codeId) {
                note(log, "index file from another version or game code: started empty");
                fresh = true;
            }
        }
        if (fresh) {
            LARGE_INTEGER zero = {};
            SetFilePointerEx(h_, zero, nullptr, FILE_BEGIN);
            SetEndOfFile(h_);
            if (!writeAt(0, head, 16)) {
                note(log, "index file cannot be written");
                CloseHandle(h_);
                h_ = INVALID_HANDLE_VALUE;
                return false;
            }
            end_ = 16;
            return true;
        }
        // read every record, 8 MB at a time; a block always holds the whole record that starts in its first 8 MB
        const uint64_t fileLen = static_cast<uint64_t>(size.QuadPart);
        const size_t step = 8u * 1024 * 1024;
        const size_t maxRecord = 16 + 2048 + 24 + kMaxBlock;
        uint64_t off = 16;
        std::vector<uint8_t> buf;
        bool torn = false;
        std::unordered_map<uint64_t, std::wstring> paths; // only with exists: the path of each live record
        while (off < fileLen) {
            const uint64_t left = fileLen - off;
            const size_t want = left < step + maxRecord ? static_cast<size_t>(left) : step + maxRecord;
            buf.resize(want);
            if (!readAt(off, buf.data(), static_cast<uint32_t>(want))) {
                torn = true;
                break;
            }
            size_t pos = 0;
            bool bad = false;
            while (pos < want && pos < step) {
                Record r;
                const uint32_t n = parseRecord(buf.data() + pos, want - pos, &r);
                if (!n) {
                    bad = true;
                    break;
                }
                const std::wstring lp = lowerPath(r.path);
                const uint64_t key = fnv1a64(lp.data(), lp.size() * 2);
                auto it = map_.find(key);
                if (it != map_.end()) dead_ += it->second.len;
                Meta m;
                m.st = r.st;
                m.off = off + pos;
                m.len = n;
                map_[key] = m;
                if (exists) paths[key] = r.path;
                pos += n;
            }
            off += pos;
            if (bad) {
                torn = true; // a record that does not parse: everything from here on is cut off
                break;
            }
        }
        end_ = off;
        if (torn || end_ < fileLen) {
            LARGE_INTEGER at;
            at.QuadPart = static_cast<LONGLONG>(end_);
            SetFilePointerEx(h_, at, nullptr, FILE_BEGIN);
            SetEndOfFile(h_);
            note(log, "a torn end of the index file was cut off");
        }
        if (exists) {
            size_t gone = 0;
            for (auto it = map_.begin(); it != map_.end();) {
                auto p = paths.find(it->first);
                if (p != paths.end() && !exists(p->second)) {
                    dead_ += it->second.len;
                    it = map_.erase(it);
                    ++gone;
                } else {
                    ++it;
                }
            }
            if (gone) {
                char text[96];
                snprintf(text, sizeof(text), "%zu files no longer there dropped", gone);
                note(log, text);
            }
        }
        // rewrite without replaced and dropped records when they are most of the file, or when the file nears its limit
        const bool most = dead_ > rewriteMin_ && dead_ * 2 > end_;
        const bool nearFull = dead_ > 0 && end_ > maxBytes_ / 4 * 3;
        if (mayCompact && (most || nearFull)) {
            if (compactLocked(file, codeId)) note(log, "index file rewritten without replaced records");
        }
        return true;
    }

    // Writes the live records to file.tmp, then replaces the file and opens it again.
    bool compactLocked(const std::wstring& file, uint32_t codeId) {
        const std::wstring tmp = file + L".tmp";
        HANDLE t = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (t == INVALID_HANDLE_VALUE) return false;
        uint32_t head[4] = {kFileMagic, kFileVersion, codeId, 0};
        DWORD put = 0;
        bool ok = WriteFile(t, head, 16, &put, nullptr) && put == 16;
        std::string rec;
        for (auto& kv : map_) {
            if (!ok) break;
            rec.resize(kv.second.len);
            ok = readAt(kv.second.off, &rec[0], kv.second.len) && WriteFile(t, rec.data(), kv.second.len, &put, nullptr) && put == kv.second.len;
        }
        CloseHandle(t);
        if (!ok) {
            DeleteFileW(tmp.c_str());
            return false;
        }
        CloseHandle(h_);
        h_ = INVALID_HANDLE_VALUE;
        if (!MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(tmp.c_str());
        return openLocked(file, codeId, nullptr, false);
    }

    SRWLOCK lock_;
    HANDLE h_ = INVALID_HANDLE_VALUE;
    std::unordered_map<uint64_t, Meta> map_;
    uint64_t end_ = 0;
    uint64_t dead_ = 0;
    uint64_t maxBytes_ = kMaxFile;
    uint64_t rewriteMin_ = 16ull * 1024 * 1024;
    bool full_ = false;
};

// ------------------------------------------------------------------ what to do with one header read

// The decision the hook makes for one CSystemFid::LoadHeaderUserData on a file in the index folder.
enum class Decide {
    PassNotIndexed, // not a .Gbx under the folder, no path, or no stat: the game reads it, nothing stored
    Serve,          // known with this size and time: the game's bytes from the index, no file read
    ReadAndStore,   // new or changed: the game reads it, the result is stored
};
// noData: the record says "no header user data" (+0x68 = 1). That is also what a read that failed once (a virus
// scanner or OneDrive holding the file) can leave, so such a record is never served: the game reads the file again.
inline Decide decide(bool indexablePath, bool statOk, Store::Look look, bool noData = false) {
    if (!indexablePath || !statOk) return Decide::PassNotIndexed;
    return look == Store::Look::Hit && !noData ? Decide::Serve : Decide::ReadAndStore;
}

// Whether the game's result may be stored at all: only a real header block (+0x68 > 1). 0 is no read, 1 is "no header
// user data", which a one-off failed read can also leave; it would stick, so it is not stored (the file is read again
// next time, as without the index).
inline bool storableBlock(uint32_t block) { return block > 1; }

// Whether a header the game just read may be stored: the file did not change while it was read (same size and time
// before and after), it is not brand new (a file written in the last 2 s may still be written), and the game got a
// class id (a failed read is not remembered).
inline bool storable(const Stat& before, bool afterOk, const Stat& after, uint64_t now, uint32_t classId) {
    if (!afterOk || !(before == after)) return false;
    if (classId == 0xffffffffu) return false;
    return before.mtime + 2ull * 10000000ull <= now;
}

} // namespace tindex
} // namespace horizon

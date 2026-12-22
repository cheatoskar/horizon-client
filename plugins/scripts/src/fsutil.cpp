#include "fsutil.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>

namespace hs {

#ifdef _WIN32

std::wstring widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

bool readFile(const std::wstring& path, std::string* out, size_t maxBytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    bool ok = GetFileSizeEx(h, &size) != 0 && static_cast<uint64_t>(size.QuadPart) <= maxBytes;
    if (ok) {
        out->assign(static_cast<size_t>(size.QuadPart), '\0');
        DWORD got = 0;
        ok = size.QuadPart == 0 || (ReadFile(h, &(*out)[0], static_cast<DWORD>(size.QuadPart), &got, nullptr) && got == size.QuadPart);
    }
    CloseHandle(h);
    return ok;
}

bool writeFile(const std::wstring& path, const std::string& data, bool append) {
    HANDLE h = CreateFileW(path.c_str(), append ? FILE_APPEND_DATA : GENERIC_WRITE, FILE_SHARE_READ, nullptr, append ? OPEN_ALWAYS : CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    const bool ok = data.empty() || (WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &put, nullptr) && put == data.size());
    CloseHandle(h);
    return ok;
}

bool fileExists(const std::wstring& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool dirExists(const std::wstring& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool makeDirs(const std::wstring& path) {
    if (path.empty()) return false;
    if (dirExists(path)) return true;
    std::wstring p = path;
    while (!p.empty() && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    const size_t cut = p.find_last_of(L"\\/");
    if (cut != std::wstring::npos && cut > 2) makeDirs(p.substr(0, cut));
    CreateDirectoryW(p.c_str(), nullptr);
    return dirExists(p);
}

namespace {

bool hidden(const WIN32_FIND_DATAW& fd) { return fd.cFileName[0] == L'.' || (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN); }

bool endsWithNoCase(const std::wstring& s, const wchar_t* suffix) {
    const size_t n = wcslen(suffix);
    return s.size() >= n && _wcsicmp(s.c_str() + s.size() - n, suffix) == 0;
}

void collect(const std::wstring& root, const std::wstring& rel, int depth, std::vector<FileStamp>* out) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((root + rel + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (hidden(fd)) continue;
        const std::wstring name = fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth < 3) collect(root, rel + name + L"\\", depth + 1, out);
            continue;
        }
        const bool manifest = depth == 0 && (_wcsicmp(name.c_str(), L"info.toml") == 0 || _wcsicmp(name.c_str(), L"info.json") == 0);
        if (!manifest && !endsWithNoCase(name, L".as")) continue;
        FileStamp f;
        f.rel = narrow(rel + name);
        std::replace(f.rel.begin(), f.rel.end(), '\\', '/');
        f.size = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        f.mtime = (static_cast<uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
        out->push_back(f);
        if (out->size() > 512) break;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void collectAll(const std::wstring& root, const std::wstring& rel, int depth, std::vector<std::string>* out, uint64_t* total) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((root + rel + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth < 4) collectAll(root, rel + fd.cFileName + L"\\", depth + 1, out, total);
            continue;
        }
        std::string r = narrow(rel + fd.cFileName);
        std::replace(r.begin(), r.end(), '\\', '/');
        out->push_back(r);
        if (total) *total += (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
    } while (FindNextFileW(h, &fd) && out->size() < 4096);
    FindClose(h);
}

} // namespace

std::vector<FileStamp> scriptFiles(const std::wstring& folder) {
    std::vector<FileStamp> v;
    std::wstring root = folder;
    if (!root.empty() && root.back() != L'\\') root += L'\\';
    collect(root, L"", 0, &v);
    std::sort(v.begin(), v.end(), [](const FileStamp& a, const FileStamp& b) { return a.rel < b.rel; });
    return v;
}

std::vector<std::string> subfolders(const std::wstring& folder) {
    std::vector<std::string> v;
    std::wstring root = folder;
    if (!root.empty() && root.back() != L'\\') root += L'\\';
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((root + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return v;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || hidden(fd)) continue;
        v.push_back(narrow(fd.cFileName));
    } while (FindNextFileW(h, &fd) && v.size() < 256);
    FindClose(h);
    std::sort(v.begin(), v.end());
    return v;
}

std::vector<std::string> listFiles(const std::wstring& folder, uint64_t* totalBytes) {
    std::vector<std::string> v;
    if (totalBytes) *totalBytes = 0;
    std::wstring root = folder;
    if (!root.empty() && root.back() != L'\\') root += L'\\';
    collectAll(root, L"", 0, &v, totalBytes);
    std::sort(v.begin(), v.end());
    return v;
}

uint64_t fileSize(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return 0;
    return (static_cast<uint64_t>(fa.nFileSizeHigh) << 32) | fa.nFileSizeLow;
}

bool deleteFile(const std::wstring& path) { return DeleteFileW(path.c_str()) != 0; }

#else // ---------------------------------------------------------------- Linux, Android (OpenTMF)

// wchar_t is UTF-32 here. Paths: '\\' from the Windows-shaped callers becomes '/'.

std::wstring widen(const std::string& s) {
    std::wstring w;
    w.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp = 0xFFFD;
        size_t n = 1;
        if (c < 0x80) cp = c;
        else if ((c >> 5) == 0x6) n = 2, cp = c & 0x1F;
        else if ((c >> 4) == 0xE) n = 3, cp = c & 0x0F;
        else if ((c >> 3) == 0x1E) n = 4, cp = c & 0x07;
        else n = 0;
        if (n == 0 || i + n > s.size()) {
            w += static_cast<wchar_t>(0xFFFD);
            i++;
            continue;
        }
        bool ok = true;
        for (size_t k = 1; k < n; k++) {
            const unsigned char cc = static_cast<unsigned char>(s[i + k]);
            if ((cc >> 6) != 0x2) ok = false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        w += static_cast<wchar_t>(ok ? cp : 0xFFFD);
        i += ok ? n : 1;
    }
    return w;
}

std::string narrow(const std::wstring& w) {
    std::string s;
    s.reserve(w.size());
    for (wchar_t wc : w) {
        uint32_t cp = static_cast<uint32_t>(wc);
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
        if (cp < 0x80) {
            s += static_cast<char>(cp);
        } else if (cp < 0x800) {
            s += static_cast<char>(0xC0 | (cp >> 6));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            s += static_cast<char>(0xE0 | (cp >> 12));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            s += static_cast<char>(0xF0 | (cp >> 18));
            s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    return s;
}

namespace {

std::string osPath(const std::wstring& path) {
    std::string p = narrow(path);
    std::replace(p.begin(), p.end(), '\\', '/');
    return p;
}

bool statPath(const std::wstring& path, struct stat* st) { return ::stat(osPath(path).c_str(), st) == 0; }

bool endsWithNoCase(const std::string& s, const char* suffix) {
    const size_t n = strlen(suffix);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++) {
        char a = s[s.size() - n + i], b = suffix[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + 32);
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + 32);
        if (a != b) return false;
    }
    return true;
}

// Entries of a folder (names without "." and ".."), each with its stat; false when it cannot be opened.
struct Entry {
    std::string name;
    bool dir = false;
    uint64_t size = 0, mtime = 0;
};
bool entries(const std::string& dir, std::vector<Entry>* out, size_t limit) {
    DIR* d = opendir(dir.empty() ? "." : dir.c_str());
    if (!d) return false;
    while (dirent* e = readdir(d)) {
        const std::string name = e->d_name;
        if (name == "." || name == "..") continue;
        struct stat st;
        if (::stat((dir + name).c_str(), &st) != 0) continue;
        Entry en;
        en.name = name;
        en.dir = S_ISDIR(st.st_mode);
        en.size = static_cast<uint64_t>(st.st_size);
        en.mtime = static_cast<uint64_t>(st.st_mtime) * 10000000ull; // 100 ns units like FILETIME (only compared)
        out->push_back(en);
        if (out->size() >= limit) break;
    }
    closedir(d);
    return true;
}

std::string withSlash(const std::wstring& folder) {
    std::string root = osPath(folder);
    if (!root.empty() && root.back() != '/') root += '/';
    return root;
}

void collect(const std::string& root, const std::string& rel, int depth, std::vector<FileStamp>* out) {
    std::vector<Entry> es;
    if (!entries(root + rel, &es, 4096)) return;
    for (const Entry& e : es) {
        if (e.name[0] == '.') continue; // hidden
        if (e.dir) {
            if (depth < 3) collect(root, rel + e.name + "/", depth + 1, out);
            continue;
        }
        const bool manifest = depth == 0 && (strcasecmp(e.name.c_str(), "info.toml") == 0 || strcasecmp(e.name.c_str(), "info.json") == 0);
        if (!manifest && !endsWithNoCase(e.name, ".as")) continue;
        FileStamp f;
        f.rel = rel + e.name;
        f.size = e.size;
        f.mtime = e.mtime;
        out->push_back(f);
        if (out->size() > 512) break;
    }
}

void collectAll(const std::string& root, const std::string& rel, int depth, std::vector<std::string>* out, uint64_t* total) {
    std::vector<Entry> es;
    if (!entries(root + rel, &es, 4096)) return;
    for (const Entry& e : es) {
        if (out->size() >= 4096) break;
        if (e.dir) {
            if (depth < 4) collectAll(root, rel + e.name + "/", depth + 1, out, total);
            continue;
        }
        out->push_back(rel + e.name);
        if (total) *total += e.size;
    }
}

} // namespace

bool readFile(const std::wstring& path, std::string* out, size_t maxBytes) {
    FILE* f = fopen(osPath(path).c_str(), "rb");
    if (!f) return false;
    struct stat st;
    bool ok = fstat(fileno(f), &st) == 0 && S_ISREG(st.st_mode) && static_cast<uint64_t>(st.st_size) <= maxBytes;
    if (ok) {
        out->assign(static_cast<size_t>(st.st_size), '\0');
        ok = st.st_size == 0 || fread(&(*out)[0], 1, out->size(), f) == out->size();
    }
    fclose(f);
    return ok;
}

bool writeFile(const std::wstring& path, const std::string& data, bool append) {
    FILE* f = fopen(osPath(path).c_str(), append ? "ab" : "wb");
    if (!f) return false;
    bool ok = data.empty() || fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = fclose(f) == 0 && ok;
    return ok;
}

bool fileExists(const std::wstring& path) {
    struct stat st;
    return statPath(path, &st) && !S_ISDIR(st.st_mode);
}

bool dirExists(const std::wstring& path) {
    struct stat st;
    return statPath(path, &st) && S_ISDIR(st.st_mode);
}

bool makeDirs(const std::wstring& path) {
    std::string p = osPath(path);
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    if (p.empty()) return false;
    for (size_t i = 1; i <= p.size(); i++) {
        if (i < p.size() && p[i] != '/') continue;
        const std::string part = p.substr(0, i);
        struct stat st;
        if (::stat(part.c_str(), &st) != 0) mkdir(part.c_str(), 0755);
    }
    struct stat st;
    return ::stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::vector<FileStamp> scriptFiles(const std::wstring& folder) {
    std::vector<FileStamp> v;
    collect(withSlash(folder), "", 0, &v);
    std::sort(v.begin(), v.end(), [](const FileStamp& a, const FileStamp& b) { return a.rel < b.rel; });
    return v;
}

std::vector<std::string> subfolders(const std::wstring& folder) {
    std::vector<std::string> v;
    std::vector<Entry> es;
    entries(withSlash(folder), &es, 4096);
    for (const Entry& e : es) {
        if (!e.dir || e.name[0] == '.') continue;
        v.push_back(e.name);
        if (v.size() >= 256) break;
    }
    std::sort(v.begin(), v.end());
    return v;
}

std::vector<std::string> listFiles(const std::wstring& folder, uint64_t* totalBytes) {
    std::vector<std::string> v;
    if (totalBytes) *totalBytes = 0;
    collectAll(withSlash(folder), "", 0, &v, totalBytes);
    std::sort(v.begin(), v.end());
    return v;
}

uint64_t fileSize(const std::wstring& path) {
    struct stat st;
    return statPath(path, &st) && !S_ISDIR(st.st_mode) ? static_cast<uint64_t>(st.st_size) : 0;
}

bool deleteFile(const std::wstring& path) { return ::unlink(osPath(path).c_str()) == 0; }

#endif // _WIN32

uint64_t signature(const std::vector<FileStamp>& files) {
    uint64_t h = 1469598103934665603ull; // FNV-1a
    auto mix = [&h](const void* p, size_t n) {
        const unsigned char* b = static_cast<const unsigned char*>(p);
        for (size_t i = 0; i < n; i++) {
            h ^= b[i];
            h *= 1099511628211ull;
        }
    };
    for (const FileStamp& f : files) {
        mix(f.rel.data(), f.rel.size());
        mix(&f.size, sizeof(f.size));
        mix(&f.mtime, sizeof(f.mtime));
    }
    mix(&h, 1); // empty list != 0
    return h;
}

namespace {
bool nameChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '_' || c == '.' || c == '-';
}
} // namespace

bool validScriptId(const std::string& name) {
    if (name.empty() || name.size() > 64 || name[0] == '.') return false;
    for (char c : name)
        if (!nameChar(c)) return false;
    return true;
}

bool safeDataName(const std::string& name) {
    if (name.empty() || name.size() > 128) return false;
    int segments = 0;
    size_t start = 0;
    while (start <= name.size()) {
        size_t end = name.find('/', start);
        if (end == std::string::npos) end = name.size();
        const std::string seg = name.substr(start, end - start);
        if (seg.empty() || seg == "." || seg == "..") return false;
        if (seg.front() == ' ' || seg.back() == ' ' || seg.back() == '.' || seg.front() == '.') return false;
        for (char c : seg)
            if (!nameChar(c)) return false;
        if (++segments > 4) return false;
        start = end + 1;
        if (end == name.size()) break;
    }
    // reserved device names (CON, NUL, COM1 ...) as a whole segment or before the first dot
    for (size_t s = 0; s < name.size();) {
        size_t e = name.find('/', s);
        if (e == std::string::npos) e = name.size();
        std::string base = name.substr(s, e - s);
        base = base.substr(0, base.find('.'));
        std::transform(base.begin(), base.end(), base.begin(), [](char c) { return static_cast<char>(c >= 'a' && c <= 'z' ? c - 32 : c); });
        if (base == "CON" || base == "PRN" || base == "AUX" || base == "NUL" ||
            (base.size() == 4 && (base.compare(0, 3, "COM") == 0 || base.compare(0, 3, "LPT") == 0) && base[3] >= '0' && base[3] <= '9'))
            return false;
        s = e + 1;
    }
    return true;
}

std::wstring folderPath(std::wstring folder) {
    if (folder.empty()) return folder;
    while (!folder.empty() && (folder.back() == L'\\' || folder.back() == L'/')) folder.pop_back();
    return folder + L'\\';
}

std::string shownPath(const std::wstring& path) {
#ifdef _WIN32
    const wchar_t sep = L'\\';
    const size_t keep = 1; // a network path starts with two
#else
    const wchar_t sep = L'/';
    const size_t keep = 0;
#endif
    std::wstring s;
    for (wchar_t c : path) {
        if (c == L'\\' || c == L'/') c = sep;
        if (c == sep && s.size() > keep && s.back() == sep) continue;
        s += c;
    }
    return narrow(s);
}

} // namespace hs

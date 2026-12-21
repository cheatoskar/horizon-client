// The few operating system calls WR Hunter makes itself: Win32 as before (the Horizon client, OpenTMF on Windows),
// POSIX for OpenTMF on Linux and Android. Paths stay in the Windows form the plugin builds them in (backslashes);
// the POSIX side turns them into '/' (OpenTMF's data_folder there already uses '/').
#pragma once

#include <cstdint>
#include <ctime>
#include <string>
#include <vector>

#include "common/util.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cwctype>
#endif

namespace wrh {
namespace plat {

struct DirEntry {
    std::wstring name;
    bool dir = false;
};

// Case-insensitive suffix test (ASCII), e.g. L".replay.gbx".
inline bool endsWithNoCase(const std::wstring& s, const wchar_t* suffix) {
    const std::wstring x(suffix);
    if (s.size() < x.size()) return false;
    for (size_t i = 0; i < x.size(); i++) {
        wchar_t a = s[s.size() - x.size() + i], b = x[i];
        if (a >= L'A' && a <= L'Z') a = static_cast<wchar_t>(a - L'A' + L'a');
        if (b >= L'A' && b <= L'Z') b = static_cast<wchar_t>(b - L'A' + L'a');
        if (a != b) return false;
    }
    return true;
}

#ifdef _WIN32
inline uint64_t tickMs() { return GetTickCount64(); }
inline bool localTime(time_t t, tm* out) { return localtime_s(out, &t) == 0; }
// Age of a file in ms (a huge number when it is missing).
inline uint64_t fileAgeMs(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return ~0ull;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER a, b;
    a.LowPart = fa.ftLastWriteTime.dwLowDateTime;
    a.HighPart = fa.ftLastWriteTime.dwHighDateTime;
    b.LowPart = now.dwLowDateTime;
    b.HighPart = now.dwHighDateTime;
    return b.QuadPart > a.QuadPart ? (b.QuadPart - a.QuadPart) / 10000ull : 0ull;
}
// The entries of a folder (path with trailing backslash) matching a FindFirstFile pattern ("*", "*.json"), without
// "." and "..", at most `limit`.
inline std::vector<DirEntry> listDir(const std::wstring& dir, const wchar_t* pattern, size_t limit) {
    std::vector<DirEntry> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + pattern).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        const std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        out.push_back(DirEntry{name, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0});
    } while (out.size() < limit && FindNextFileW(h, &fd));
    FindClose(h);
    return out;
}
inline bool copyFile(const std::wstring& from, const std::wstring& to) { return CopyFileW(from.c_str(), to.c_str(), FALSE) != 0; }
inline bool deleteFile(const std::wstring& path) { return DeleteFileW(path.c_str()) != 0; }
inline bool moduleLoaded(const wchar_t* name) { return GetModuleHandleW(name) != nullptr; }
// A path as the host takes it (play_map_file).
inline std::string hostPath(const std::wstring& path) { return horizon::utf8(path); }
#else
inline std::string osPath(const std::wstring& path) {
    std::wstring p = path;
    for (wchar_t& c : p)
        if (c == L'\\') c = L'/';
    return horizon::utf8(p);
}
inline uint64_t tickMs() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
inline bool localTime(time_t t, tm* out) { return localtime_r(&t, out) != nullptr; }
inline uint64_t fileAgeMs(const std::wstring& path) {
    struct stat st;
    if (stat(osPath(path).c_str(), &st) != 0) return ~0ull;
    const time_t now = time(nullptr);
    return now > st.st_mtime ? static_cast<uint64_t>(now - st.st_mtime) * 1000ull : 0ull;
}
// pattern: "*" or "*.<ext>" (all WR Hunter uses).
inline std::vector<DirEntry> listDir(const std::wstring& dir, const wchar_t* pattern, size_t limit) {
    std::vector<DirEntry> out;
    const std::string d = osPath(dir);
    DIR* h = opendir(d.c_str());
    if (!h) return out;
    const std::wstring pat(pattern);
    const std::wstring ext = pat.size() > 1 && pat[0] == L'*' ? pat.substr(1) : std::wstring();
    while (dirent* e = readdir(h)) {
        const std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        struct stat st;
        const bool isDir = stat((d + (d.empty() || d.back() == '/' ? "" : "/") + n).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
        const std::wstring name = horizon::wide(n);
        if (!ext.empty() && (isDir || !endsWithNoCase(name, ext.c_str()))) continue;
        out.push_back(DirEntry{name, isDir});
        if (out.size() >= limit) break;
    }
    closedir(h);
    return out;
}
inline bool copyFile(const std::wstring& from, const std::wstring& to) {
    std::string data;
    return horizon::readFile(from, data) && horizon::writeFileAtomic(to, data);
}
inline bool deleteFile(const std::wstring& path) { return unlink(osPath(path).c_str()) == 0; }
inline bool moduleLoaded(const wchar_t*) { return false; } // no Competition Patch outside the Windows game
inline std::string hostPath(const std::wstring& path) { return osPath(path); }
#endif

} // namespace plat
} // namespace wrh

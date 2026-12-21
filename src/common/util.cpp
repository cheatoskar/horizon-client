#include <cwchar>
#include <cwctype>
#include "common/util.h"

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <sys/stat.h>
#include <unistd.h>

#include <ctime>
#endif

#include <cstdio>
#include <vector>

#ifdef _WIN32
#pragma comment(lib, "bcrypt.lib")
#endif

namespace horizon {

#ifdef _WIN32

std::string utf8(const wchar_t* w) {
    if (!w || !*w) return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return std::string();
    std::string out(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &out[0], n, nullptr, nullptr);
    return out;
}

std::string utf8(const std::wstring& w) { return utf8(w.c_str()); }

std::wstring wide(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 1) return std::wstring();
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &out[0], n);
    return out;
}

bool readFile(const std::wstring& path, std::string& out) {
    out.clear();
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size = {};
    bool ok = GetFileSizeEx(f, &size) && size.QuadPart < (64LL << 20);
    if (ok && size.QuadPart > 0) {
        out.resize(static_cast<size_t>(size.QuadPart));
        DWORD got = 0;
        ok = ReadFile(f, &out[0], static_cast<DWORD>(out.size()), &got, nullptr) && got == out.size();
    }
    CloseHandle(f);
    if (!ok) out.clear();
    return ok;
}

bool writeFileAtomic(const std::wstring& path, const std::string& data) {
    const std::wstring tmp = path + L".tmp";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = data.empty() || (WriteFile(f, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) && written == data.size());
    FlushFileBuffers(f);
    CloseHandle(f);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

bool fileExists(const std::wstring& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool dirExists(const std::wstring& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool ensureDir(const std::wstring& path) {
    std::wstring p = path;
    while (!p.empty() && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    if (p.empty()) return false;
    if (dirExists(p)) return true;
    const size_t slash = p.find_last_of(L"\\/");
    if (slash != std::wstring::npos && slash > 2) ensureDir(p.substr(0, slash));
    return CreateDirectoryW(p.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}

std::wstring folderOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash + 1);
}

std::wstring modulePath(void* module) {
    std::vector<wchar_t> buf(32768);
    const DWORD n = GetModuleFileNameW(static_cast<HMODULE>(module), buf.data(), static_cast<DWORD>(buf.size()));
    if (n == 0 || n >= buf.size()) return std::wstring();
    return std::wstring(buf.data(), n);
}

std::string nowText() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    char buf[32];
    snprintf(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u:%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return buf;
}

std::string nowFileStamp() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    char buf[32];
    snprintf(buf, sizeof(buf), "%04u-%02u-%02u_%02u-%02u-%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return buf;
}

#else
// Linux/Android (the Horizon plugins built for OpenTMF): the same with POSIX calls. Paths may come in the Windows form
// the plugins build them in: backslashes become '/'. wchar_t is UTF-32 there.
namespace {
std::string osPath(const std::wstring& path) {
    std::wstring p = path;
    for (wchar_t& c : p)
        if (c == L'\\') c = L'/';
    return utf8(p);
}
} // namespace

std::string utf8(const wchar_t* w) {
    std::string out;
    if (!w) return out;
    for (; *w; ++w) {
        const unsigned u = static_cast<unsigned>(*w);
        if (u < 0x80) out += static_cast<char>(u);
        else if (u < 0x800) { out += static_cast<char>(0xC0 | (u >> 6)); out += static_cast<char>(0x80 | (u & 0x3F)); }
        else if (u < 0x10000) { out += static_cast<char>(0xE0 | (u >> 12)); out += static_cast<char>(0x80 | ((u >> 6) & 0x3F)); out += static_cast<char>(0x80 | (u & 0x3F)); }
        else { out += static_cast<char>(0xF0 | (u >> 18)); out += static_cast<char>(0x80 | ((u >> 12) & 0x3F)); out += static_cast<char>(0x80 | ((u >> 6) & 0x3F)); out += static_cast<char>(0x80 | (u & 0x3F)); }
    }
    return out;
}

std::string utf8(const std::wstring& w) { return utf8(w.c_str()); }

std::wstring wide(const std::string& s) {
    std::wstring out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        unsigned u = c;
        size_t n = 1;
        if (c >= 0xF0) { u = c & 0x07u; n = 4; }
        else if (c >= 0xE0) { u = c & 0x0Fu; n = 3; }
        else if (c >= 0xC0) { u = c & 0x1Fu; n = 2; }
        if (i + n > s.size()) n = s.size() - i;
        for (size_t k = 1; k < n; k++) u = (u << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3Fu);
        out += static_cast<wchar_t>(u);
        i += n;
    }
    return out;
}

bool readFile(const std::wstring& path, std::string& out) {
    out.clear();
    FILE* f = fopen(osPath(path).c_str(), "rb");
    if (!f) return false;
    long size = -1;
    if (fseek(f, 0, SEEK_END) == 0) size = ftell(f);
    bool ok = size >= 0 && size < (64L << 20) && fseek(f, 0, SEEK_SET) == 0;
    if (ok && size > 0) {
        out.resize(static_cast<size_t>(size));
        ok = fread(&out[0], 1, out.size(), f) == out.size();
    }
    fclose(f);
    if (!ok) out.clear();
    return ok;
}

bool writeFileAtomic(const std::wstring& path, const std::string& data) {
    const std::string p = osPath(path), tmp = p + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = data.empty() || fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = fflush(f) == 0 && ok;
    fsync(fileno(f));
    fclose(f);
    if (!ok || rename(tmp.c_str(), p.c_str()) != 0) {
        unlink(tmp.c_str());
        return false;
    }
    return true;
}

bool fileExists(const std::wstring& path) {
    struct stat st;
    return stat(osPath(path).c_str(), &st) == 0 && !S_ISDIR(st.st_mode);
}

bool dirExists(const std::wstring& path) {
    struct stat st;
    return stat(osPath(path).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool ensureDir(const std::wstring& path) {
    std::wstring p = path;
    while (!p.empty() && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    if (p.empty()) return false;
    if (dirExists(p)) return true;
    const size_t slash = p.find_last_of(L"\\/");
    if (slash != std::wstring::npos && slash > 0) ensureDir(p.substr(0, slash));
    return mkdir(osPath(p).c_str(), 0755) == 0 || dirExists(p);
}

std::wstring folderOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash + 1);
}

std::wstring modulePath(void*) { return std::wstring(); } // not used by the plugins built for OpenTMF

namespace {
std::string stamp(const char* fmt) {
    const time_t now = time(nullptr);
    tm t;
    char buf[32] = "";
    if (localtime_r(&now, &t)) strftime(buf, sizeof(buf), fmt, &t);
    return buf;
}
} // namespace

std::string nowText() { return stamp("%Y-%m-%d %H:%M:%S"); }
std::string nowFileStamp() { return stamp("%Y-%m-%d_%H-%M-%S"); }
#endif

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) b--;
    return s.substr(a, b - a);
}

bool validId(const std::string& id) {
    if (id.empty() || id.size() > 64 || id[0] == '.') return false;
    for (char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        if (!ok) return false;
    }
    return id.find("..") == std::string::npos;
}

#ifdef _WIN32
bool sha256File(const std::wstring& path, std::string& hexOut) {
    hexOut.clear();
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = false;
    std::vector<unsigned char> buf(1 << 16);
    unsigned char digest[32];
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
        BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        ok = true;
        for (;;) {
            DWORD got = 0;
            if (!ReadFile(f, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr)) {
                ok = false;
                break;
            }
            if (got == 0) break;
            if (BCryptHashData(hash, buf.data(), got, 0) != 0) {
                ok = false;
                break;
            }
        }
        if (ok) ok = BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0;
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(f);
    if (!ok) return false;
    static const char* hex = "0123456789abcdef";
    for (unsigned char b : digest) {
        hexOut += hex[b >> 4];
        hexOut += hex[b & 15];
    }
    return true;
}
#else
bool sha256File(const std::wstring&, std::string& hexOut) { // no hashing in the OpenTMF builds (the host checks packages)
    hexOut.clear();
    return false;
}
#endif

// "My run.Replay.Gbx" -> "My run"; path separators and other characters Windows refuses become '_'.
// The game's FilterFileName runs on the result as well.
std::wstring replayStemFromName(const std::wstring& name) {
    std::wstring s = name;
    const std::wstring ext = L".replay.gbx";
    if (s.size() >= ext.size()) {
        std::wstring tail = s.substr(s.size() - ext.size());
        for (auto& c : tail) c = static_cast<wchar_t>(towlower(c));
        if (tail == ext) s.resize(s.size() - ext.size());
    }
    for (auto& c : s)
        if (c < 32 || wcschr(L"\\/:*?\"<>|", c)) c = L'_';
    while (!s.empty() && (s.back() == L' ' || s.back() == L'.')) s.pop_back();
    if (s.size() > 120) s.resize(120);
    return s;
}

} // namespace horizon

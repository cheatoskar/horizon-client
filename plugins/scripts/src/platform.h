// The few OS calls Horizon Scripts needs besides files (fsutil.h): a millisecond clock, local time and a
// case-blind compare. Windows (Horizon Client x86, OpenTMF x64) keeps the Win32/CRT calls it always used;
// Linux and Android (OpenTMF) get the POSIX/C++ equivalents.
#pragma once

#include <stdint.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <strings.h>

#include <chrono>
#endif

namespace hs {

// The game's clock in ms since some fixed point (GetTickCount64 on Windows, a steady clock elsewhere).
inline uint64_t tickMs() {
#ifdef _WIN32
    return GetTickCount64();
#else
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}

// Local wall-clock time of t. False on error.
inline bool localTime(time_t t, struct tm* out) {
#ifdef _WIN32
    return localtime_s(out, &t) == 0;
#else
    return localtime_r(&t, out) != nullptr;
#endif
}

// ASCII case-blind strcmp.
inline int stricmpAscii(const char* a, const char* b) {
#ifdef _WIN32
    return _stricmp(a, b);
#else
    return strcasecmp(a, b);
#endif
}

// Copies src into buf (size bytes), cut at size-1 and always terminated.
inline void copyCut(char* buf, size_t size, const char* src) {
    if (!size) return;
#ifdef _WIN32
    strncpy_s(buf, size, src, _TRUNCATE);
#else
    const size_t n = strnlen(src, size - 1);
    memcpy(buf, src, n);
    buf[n] = 0;
#endif
}

} // namespace hs

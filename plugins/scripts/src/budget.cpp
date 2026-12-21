#include "budget.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <chrono>
#endif

namespace hs {

uint64_t Budget::qpcMicros() {
#ifdef _WIN32
    static LARGE_INTEGER freq = {};
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return static_cast<uint64_t>(now.QuadPart / freq.QuadPart) * 1000000ull +
           static_cast<uint64_t>(now.QuadPart % freq.QuadPart) * 1000000ull / static_cast<uint64_t>(freq.QuadPart);
#else
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}

Budget::Budget(Clock clock) : clock_(clock ? clock : &Budget::qpcMicros) {}

void Budget::start(double limitMs) {
    limitMs_ = limitMs;
    calls_ = 0;
    expired_ = false;
    startUs_ = clock_();
}

bool Budget::expired() {
    if (expired_) return true;
    if ((++calls_ & 31u) != 0) return false;
    expired_ = elapsedMs() >= limitMs_;
    return expired_;
}

double Budget::elapsedMs() const { return static_cast<double>(clock_() - startUs_) / 1000.0; }

} // namespace hs

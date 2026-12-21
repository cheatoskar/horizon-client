// Input Display: where the shown values come from. The drawing (input_display.cpp) is the same on every host;
// one of two files gives the values:
//   source_horizon.cpp  Horizon Client: the local car from game memory by reflection member names
//                       (client-common/gameread) and a watched replay's recorded input events (replayinput).
//   source_opentmf.cpp  OpenTMF: get_car_state(OTMF_CAR_FOLLOWED), live and replay inputs as the physics got them.
// The build takes exactly one of them (build_plugin.cmd: Horizon; sdk/opentmf/plugins: OpenTMF).
#pragma once

#include <stdint.h>

#include <memory>

#include "gameread.h"
#include "horizon_plugin.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <chrono>
#endif

namespace inp {

struct Reading {
    bool inRace = false;      // a race with the player's car
    ck::Car car;              // what is shown now: the player's car, or the watched replay's
    bool fromReplay = false;  // car is the replay's
};

class Source {
public:
    virtual ~Source() {}
    virtual void read(Reading* out) = 0;                 // once per shown frame
    virtual const char* whyEmpty(bool inRace) const = 0; // nothing to show: why (menu "Now", the dimmed widget)
    virtual int replayTimeMs() const = 0;                // the replay's time while fromReplay, else -1
    virtual bool replayEditor() const = 0;
};

// Defined by the one source file in the build. Logs what it found.
std::unique_ptr<Source> makeSource(const HorizonHostApi* host);

// The filters' clock in ms (GetTickCount64 on Windows as before).
inline uint64_t tickMs() {
#ifdef _WIN32
    return GetTickCount64();
#else
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}

} // namespace inp

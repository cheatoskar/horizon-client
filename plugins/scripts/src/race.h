// Game::CurrentRace(): the run of the car the camera follows, typed, the same on every host. Horizon Client reads it
// from the game's memory by reflection member names (client-common/gameread, race_horizon.cpp); OpenTMF hands it
// out with get_car_state / get_checkpoint_times (opentmf/race_opentmf.cpp). Read only, no positions (TMX rules).
#pragma once

#include <stdint.h>

#include <vector>

#include "horizon_plugin.h"

namespace hs {

struct RaceData {
    bool valid = false;           // a race with a car was found
    bool running = false;         // the run is on (after the start, before the finish)
    bool finished = false;
    bool replay = false;          // the car is a replay's (OpenTMF only; Horizon: false)
    int timeMs = -1;              // race time now (running) or the final time (finished), -1 unknown
    int checkpoints = 0;          // entries in cpTimes
    int respawns = -1;            // -1 unknown (Horizon Client does not read it)
    int lap = -1;                 // -1 unknown
    float speedKmh = -1.0f;       // -1 unknown
    int gear = -1;
    float rpm = -1.0f;
    bool inputs = false;          // steer/gas/brake are known
    float steer = 0.0f, gas = 0.0f, brake = 0.0f; // -1..1, 0..1, 0..1, as the physics got them
    std::vector<int> cpTimes;     // race time at each checkpoint passed, the finish last once finished
};

// Fills *out (reset by the caller). Never throws; leaves valid false when nothing is known.
void readRace(const HorizonHostApi* host, RaceData* out);
// Forgets cached readers (plugin shutdown).
void raceShutdown();

} // namespace hs

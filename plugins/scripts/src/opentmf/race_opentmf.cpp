// Game::CurrentRace() on OpenTMF: get_car_state(OTMF_CAR_FOLLOWED) and get_checkpoint_times (opentmf_plugin.h).
// The car the camera follows: the player's live car, or the replay's car while one plays.
#include "race.h"

#include "horizon_on_opentmf.h"

namespace hs {

void readRace(const HorizonHostApi*, RaceData* out) {
    const OtmfHostApi* h = hzot::host();
    if (!h || !h->get_car_state) return;
    OtmfCarState cs = {};
    cs.size = sizeof(cs);
    if (h->get_car_state(hzot::plugin(), OTMF_CAR_FOLLOWED, &cs) != OTMF_OK || !(cs.flags & OTMF_CAR_VALID)) return;
    out->valid = true;
    out->running = (cs.flags & OTMF_CAR_RUNNING) != 0 && cs.race_time_ms > 0; // set in the countdown too, where Horizon says false
    out->finished = (cs.flags & OTMF_CAR_FINISHED) != 0;
    out->replay = (cs.flags & OTMF_CAR_REPLAY) != 0;
    out->timeMs = cs.race_time_ms;
    out->respawns = cs.respawns;
    out->lap = cs.lap;
    out->speedKmh = cs.speed_kmh;
    out->gear = cs.gear;
    out->rpm = cs.rpm;
    out->inputs = true;
    out->steer = cs.steer;
    out->gas = cs.gas;
    out->brake = cs.brake;
    if (h->get_checkpoint_times) {
        int32_t buf[256];
        const int32_t n = h->get_checkpoint_times(hzot::plugin(), OTMF_CAR_FOLLOWED, buf, 256);
        for (int32_t i = 0; i < n && i < 256; i++) out->cpTimes.push_back(buf[i]);
    }
    out->checkpoints = static_cast<int>(out->cpTimes.size());
}

void raceShutdown() {}

} // namespace hs

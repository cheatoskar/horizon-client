// Input Display on OpenTMF (source.h): get_car_state(OTMF_CAR_FOLLOWED) gives steer, gas and brake as the physics got
// them, live or from the replay that plays, with speed, gear and rpm. No game memory, no replay file parsing.
#include "source.h"

#include "horizon_on_opentmf.h"

namespace inp {
namespace {

class OpenTmfSource : public Source {
public:
    void read(Reading* out) override {
        *out = Reading();
        replayMs_ = -1;
        const OtmfHostApi* h = hzot::host();
        if (!h || !h->get_car_state) return;
        OtmfCarState cs = {};
        cs.size = sizeof(cs);
        if (h->get_car_state(hzot::plugin(), OTMF_CAR_FOLLOWED, &cs) != OTMF_OK || !(cs.flags & OTMF_CAR_VALID)) return;
        const bool replay = (cs.flags & OTMF_CAR_REPLAY) != 0;
        out->inRace = !replay;
        out->fromReplay = replay;
        if (replay) replayMs_ = cs.race_time_ms;
        out->car.ok = ck::plausibleInput(cs.steer, cs.gas, cs.brake);
        out->car.steer = cs.steer;
        out->car.gas = cs.gas;
        out->car.brake = cs.brake;
        out->car.haveSpeed = cs.speed_kmh >= 0.0f;
        out->car.speedKmh = cs.speed_kmh;
        out->car.haveGear = OTMF_HAS(OtmfCarState, &cs, gear);
        out->car.gear = cs.gear;
        out->car.haveRpm = OTMF_HAS(OtmfCarState, &cs, rpm) && cs.rpm >= 0.0f;
        out->car.rpm = cs.rpm;
    }
    const char* whyEmpty(bool inRace) const override { return inRace ? "No data" : "Waiting for race"; }
    int replayTimeMs() const override { return replayMs_; }
    bool replayEditor() const override { return false; }

private:
    int replayMs_ = -1;
};

} // namespace

std::unique_ptr<Source> makeSource(const HorizonHostApi* host) {
    host->log(host->plugin, HORIZON_LOG_INFO, "car read through OpenTMF's get_car_state (live and replays)");
    return std::unique_ptr<Source>(new OpenTmfSource());
}

} // namespace inp

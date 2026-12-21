// Game::CurrentRace() on Horizon Client: the local player's run and car through client-common/gameread.
// Offsets by reflection member name from the host (reflect_offset); this file never initialises the reflect module
// itself, so the Reflection API's state (api_reflection.cpp) stays exactly as it was. Polled only when a script asks.
#include "race.h"

#include <memory>
#include <string>

#include "gameread.h"

namespace hs {
namespace {

const HorizonHostApi* g_raceHost = nullptr;
std::unique_ptr<ck::Reader> g_reader;
ck::LiveMem g_mem;

int hostOffset(const char* cls, const char* member) {
    return g_raceHost && g_raceHost->reflect_offset ? g_raceHost->reflect_offset(cls, member) : -1;
}

} // namespace

void readRace(const HorizonHostApi* host, RaceData* out) {
    if (!host || !host->engine_pointer) return;
    if (!g_reader || g_raceHost != host) {
        g_raceHost = host;
        const HorizonGameInfo* gi = host->game_info ? host->game_info() : nullptr;
        const bool forever = gi && (gi->game & HORIZON_GAME_FOREVER);
        std::string missing;
        g_reader.reset(new ck::Reader(ck::resolveLayout(forever ? ck::Engine::Forever : ck::Engine::Legacy, &hostOffset, &missing)));
    }
    g_reader->poll(g_mem, reinterpret_cast<uintptr_t>(host->engine_pointer(HORIZON_ENGINE_RACE)));
    const ck::Run& r = g_reader->run();
    const ck::Car& c = g_reader->car();
    out->valid = r.race;
    out->running = r.state == 1;
    out->finished = r.state == 2;
    out->timeMs = r.timeMs;
    out->cpTimes = r.cps;
    out->checkpoints = static_cast<int>(r.cps.size());
    out->inputs = c.ok;
    if (c.ok) {
        out->steer = c.steer;
        out->gas = c.gas;
        out->brake = c.brake;
    }
    if (c.haveSpeed) out->speedKmh = c.speedKmh;
    if (c.haveGear) out->gear = c.gear;
    if (c.haveRpm) out->rpm = c.rpm;
}

void raceShutdown() {
    g_reader.reset();
    g_raceHost = nullptr;
}

} // namespace hs

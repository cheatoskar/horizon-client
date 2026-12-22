// WR Hunter on OpenTMF (game.h): everything through OpenTMF's plugin ABI, nothing from memory.
//   the run       get_car_state(0) + get_checkpoint_times(0): local player 0's race time and checkpoint times
//   ghosts        ghost_count / get_ghost / get_ghost_checkpoints (times only; OpenTMF has no ghost positions)
//   replays       get_car_state(OTMF_CAR_FOLLOWED) with OTMF_CAR_REPLAY: the watched run's time and the checkpoints
//                 it passed so far (the finish when it gets there); respawns counted while watching
//   map UID       the event's map, else current_map()
//   TMX           tmx_direct.cpp: the bridge's paths answered with http_request against tmnf/tmuf.exchange
#include "game.h"

#include <climits>

#include "common/util.h"
#include "horizon_on_opentmf.h"
#include "tmx_direct.h"

namespace wrh {
namespace {

int32_t HORIZON_CALL directState(void) { return HORIZON_BRIDGE_CONNECTED; }

HorizonResult HORIZON_CALL directRequest(HorizonPluginHandle, const char* method, const char* path, const void*, uint32_t,
                                         HorizonBridgeCallback cb, void* user) {
    return tmxDirectRequest(method, path, cb, user);
}

// A finished run's list ends with the finish; OpenTMF may leave it out until the next read: added here.
void readCps(int32_t car, const OtmfCarState& cs, std::vector<int>* out) {
    const OtmfHostApi* h = hzot::host();
    out->clear();
    int32_t buf[256];
    const int32_t n = h->get_checkpoint_times ? h->get_checkpoint_times(hzot::plugin(), car, buf, 256) : 0;
    for (int32_t i = 0; i < n && i < 256; i++) out->push_back(buf[i]);
    if ((cs.flags & OTMF_CAR_FINISHED) && cs.race_time_ms > 0 && (out->empty() || out->back() != cs.race_time_ms)) out->push_back(cs.race_time_ms);
}

bool readGhost(int32_t i, ck::GhostTimes* out) {
    const OtmfHostApi* h = hzot::host();
    OtmfGhostInfo g = {};
    g.size = sizeof(g);
    if (h->get_ghost(hzot::plugin(), i, &g) != OTMF_OK || g.finish_ms <= 0) return false;
    out->raceTime = g.finish_ms;
    out->cps.clear();
    int32_t buf[256];
    const int32_t n = h->get_ghost_checkpoints ? h->get_ghost_checkpoints(hzot::plugin(), i, buf, 256) : 0;
    for (int32_t k = 0; k < n && k < 256; k++) out->cps.push_back(buf[k]);
    if (out->cps.empty() || out->cps.back() != g.finish_ms) out->cps.push_back(g.finish_ms);
    return true;
}

class OpenTmfGame : public Game {
public:
    explicit OpenTmfGame(const HorizonHostApi* host) {
        api_ = *host;
        api_.bridge_request = &directRequest;
        api_.bridge_state = &directState;
        host->log(host->plugin, HORIZON_LOG_INFO, "times from OpenTMF's get_car_state / get_checkpoint_times; TMX straight from the exchange");
    }
    ~OpenTmfGame() override { tmxDirectCancel(); }

    bool polled() const override { return true; }

    std::string mapUid(const HorizonEvent* e) override {
        if (e && e->map && e->map->uid && *e->map->uid) return e->map->uid;
        const OtmfHostApi* h = hzot::host();
        const OtmfMapInfo* m = h && h->current_map ? h->current_map(hzot::plugin()) : nullptr;
        return m && m->uid ? m->uid : "";
    }

    const ck::Run* pollRun() override {
        run_ = ck::Run();
        const OtmfHostApi* h = hzot::host();
        if (!h || !h->get_car_state) return nullptr;
        OtmfCarState cs = {};
        cs.size = sizeof(cs);
        if (h->get_car_state(hzot::plugin(), 0, &cs) != OTMF_OK || !(cs.flags & OTMF_CAR_VALID) || (cs.flags & OTMF_CAR_REPLAY)) return nullptr;
        run_.race = true;
        // OTMF_CAR_RUNNING is set in the countdown too (race time 0): that is still "before the start" on Horizon
        run_.state = (cs.flags & OTMF_CAR_FINISHED) ? 2 : (cs.flags & OTMF_CAR_RUNNING) && cs.race_time_ms > 0 ? 1 : 0;
        run_.timeMs = cs.race_time_ms;
        run_.cpsFromList = true;
        readCps(0, cs, &run_.cps);
        return &run_;
    }

    bool bestGhost(ck::GhostTimes* out) override {
        std::vector<ck::GhostTimes> all;
        if (!raceGhosts(&all) || all.empty()) return false;
        size_t best = 0;
        for (size_t i = 1; i < all.size(); i++)
            if (all[i].raceTime < all[best].raceTime) best = i;
        *out = all[best];
        return true;
    }

    bool raceGhosts(std::vector<ck::GhostTimes>* out) override {
        out->clear();
        const OtmfHostApi* h = hzot::host();
        if (!h || !h->ghost_count || !h->get_ghost) return false;
        const int32_t n = h->ghost_count(hzot::plugin());
        for (int32_t i = 0; i < n && i < 64; i++) {
            ck::GhostTimes g;
            if (readGhost(i, &g)) out->push_back(g);
        }
        return true;
    }

    bool followsReplays() const override { return true; }

    bool replayRun(ReplayRun* out) override {
        const OtmfHostApi* h = hzot::host();
        if (!h || !h->get_car_state) return false;
        OtmfCarState cs = {};
        cs.size = sizeof(cs);
        if (h->get_car_state(hzot::plugin(), OTMF_CAR_FOLLOWED, &cs) != OTMF_OK || !(cs.flags & OTMF_CAR_VALID) || !(cs.flags & OTMF_CAR_REPLAY))
            return false;
        // rewound (or another replay): the respawns seen so far no longer hold
        if (cs.race_time_ms < lastMs_) respawnAt_.clear();
        lastMs_ = cs.race_time_ms;
        if (cs.respawns >= 0)
            while (static_cast<int>(respawnAt_.size()) < cs.respawns) respawnAt_.push_back(cs.race_time_ms);
        std::vector<int> cps;
        readCps(OTMF_CAR_FOLLOWED, cs, &cps);
        if (!(cs.flags & OTMF_CAR_FINISHED)) cps.push_back(INT_MAX); // the finish is not known before it comes
        *out = replayRunAt(cps, cs.race_time_ms, respawnAt_, cs.respawns);
        return true;
    }

    // OpenTMF gives the map's checkpoint count (per lap, without the finish); lap maps stay unknown here.
    int replayTotal() const override {
        const OtmfHostApi* h = hzot::host();
        const OtmfMapInfo* m = h && h->current_map ? h->current_map(hzot::plugin()) : nullptr;
        if (!m || !OTMF_HAS(OtmfMapInfo, m, checkpoint_count) || m->checkpoint_count < 0 || m->laps > 1) return -1;
        return m->checkpoint_count;
    }

    void replayGone() override {
        respawnAt_.clear();
        lastMs_ = -1;
    }

    int pause() override { return tmxDirectPause(); }

    // OpenTMF saves the player's own replays next to the plugins: <data>/replays/.
    std::wstring ownReplays() const override {
        const OtmfHostApi* h = hzot::host();
        const OtmfGameInfo* g = h && h->game_info ? h->game_info() : nullptr;
        if (!OTMF_HAS(OtmfGameInfo, g, plugins_folder) || !g->plugins_folder) return std::wstring();
        std::wstring p = horizon::wide(g->plugins_folder);
        for (wchar_t& c : p)
            if (c == L'/') c = L'\\';
        while (!p.empty() && p.back() == L'\\') p.pop_back();
        const size_t cut = p.find_last_of(L'\\');
        return cut == std::wstring::npos ? std::wstring() : p.substr(0, cut + 1) + L"replays\\";
    }

    const HorizonHostApi* host() override { return &api_; }
    const char* splitSource() const override { return "CP list"; }

private:
    HorizonHostApi api_;
    ck::Run run_;
    std::vector<int> respawnAt_;
    int lastMs_ = -1;
};

} // namespace

std::unique_ptr<Game> makeGame(const HorizonHostApi* host) { return std::unique_ptr<Game>(new OpenTmfGame(host)); }

} // namespace wrh

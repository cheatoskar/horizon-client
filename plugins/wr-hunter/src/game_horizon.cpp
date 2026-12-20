// WR Hunter on the Horizon client (game.h): the code that read the game in wr_hunter.cpp until 0.2.3, moved here
// unchanged. TMNF/TMUF: read-only polling of the local player's checkpoint list and the race's ghosts
// (client-common/gameread), by reflection member names; no hook, no write, no game call (Competition Patch 2.0 rule).
// Replays: the watched ghost's run at the replay's time (client-common/replayinput, legacyreplay.h).
#define HORIZON_PLUGIN_BUILD
#include <windows.h>

#include "game.h"

#include "ckui.h"
#include "legacyreplay.h"
#include "mapident.h"
#include "replayinput.h"

namespace wrh {
namespace {

class HorizonGame : public Game {
public:
    explicit HorizonGame(const HorizonHostApi* host) : host_(host) {
        forever_ = ck::isForever(host);
        const bool reflect = ck::liveReflectInit(host);
        std::string missing;
        const ck::Layout L = ck::resolveLayout(forever_ ? ck::Engine::Forever : ck::Engine::Legacy, &ck::liveOffset, &missing);
        reader_.reset(new ck::Reader(L));
        if (forever_ && reflect) {
            // replays: the watched ghost's run (without the class names any readable object would pass as a clip viewer)
            std::string rmissing;
            replay_.reset(new ck::ReplayWatcher(ck::replayLayout(&ck::liveOffset, &rmissing)));
            host->log(host->plugin, HORIZON_LOG_INFO, "replays: the run widgets follow the replay's ghost; %s", rmissing.c_str());
        } else if (reflect) {
            // ESWC, Sunrise, Original: the replay's clock from the exe's code (client-common/legacyreplay.h)
            const HorizonGameInfo* gi = host->game_info ? host->game_info() : nullptr;
            std::string rlog;
            const ck::LegacyReplayLayout LL = gi ? ck::legacyReplayLayout(mem_, &ck::liveOffset, gi->exe_timestamp, gi->exe_base, &rlog)
                                                 : ck::LegacyReplayLayout();
            if (LL.ok) replay_.reset(new ck::ReplayWatcher(LL));
            host->log(host->plugin, HORIZON_LOG_INFO, "replays: %s", gi ? rlog.c_str() : "no game info: the run widgets stay hidden in replays");
        }
        host->log(host->plugin, HORIZON_LOG_INFO, "times from %s; reflection %s; %s",
                  forever_ ? "the player's checkpoint list (read only, once a frame)" : "the host's checkpoint events", reflect ? "ready" : "not available",
                  missing.c_str());
    }

    bool polled() const override { return forever_; }

    std::string mapUid(const HorizonEvent* e) override {
        if (e && e->map && e->map->uid && *e->map->uid) return e->map->uid;
        const uintptr_t challenge = reinterpret_cast<uintptr_t>(e && e->engine_challenge ? e->engine_challenge : host_->engine_pointer(HORIZON_ENGINE_CHALLENGE));
        if (!challenge) return std::string();
        ensureIds();
        return ck::challengeUid(mem_, ids_, challenge, &uidOffset_);
    }

    const ck::Run* pollRun() override {
        if (!reader_) return nullptr;
        void* race = host_->engine_pointer(HORIZON_ENGINE_RACE);
        reader_->poll(mem_, reinterpret_cast<uintptr_t>(race));
        return &reader_->run();
    }

    bool bestGhost(ck::GhostTimes* out) override { return reader_ && reader_->bestGhost(mem_, out); }
    bool raceGhosts(std::vector<ck::GhostTimes>* out) override { return reader_ && reader_->raceGhosts(mem_, out); }

    bool followsReplays() const override { return replay_ && reader_; }

    // In a replay: the watched ghost's run at the replay's time (read only, as Input Display reads its inputs). Its checkpoint
    // list (TMNF/TMUF CGameCtnGhost +0x94, the one the race's ghosts have; ESWC/Sunrise/Original CConstructionGhost +0x88,
    // client-common/legacyreplay.h), checked against its race time; the respawns from its recorded "Respawn" presses.
    bool replayRun(ReplayRun* out) override {
        if (!followsReplays()) return false;
        ensureIds();
        replay_->poll(mem_, ids_, reinterpret_cast<uintptr_t>(host_->engine_pointer(HORIZON_ENGINE_APP)));
        const uintptr_t ghost = replay_->playing() ? replay_->ghost() : 0;
        if (ghost && (ghost != replayGhost_ || replayCps_.empty())) {
            replayGhost_ = ghost;
            replayCps_.clear();
            std::vector<int> cps;
            int raceTime = -1;
            if (replay_->ghostRun(mem_, &cps, &raceTime) && !cps.empty()) {
                if (raceTime > 0 && cps.back() == raceTime) replayCps_ = cps;      // a finished run: the finish last
                else if (raceTime <= 0) {                                           // not finished: no finish to reach
                    replayCps_ = cps;
                    replayCps_.push_back(0x7fffffff);
                }
            }
            host_->log(host_->plugin, HORIZON_LOG_INFO, "replay: ghost found, %u checkpoint times%s", static_cast<unsigned>(cps.size()),
                       replayCps_.empty() ? " (not usable: the run widgets stay hidden)" : "");
        }
        if (!ghost || ghost != replayGhost_ || replayCps_.empty()) return false;
        std::vector<int> respawnTimes;
        const int respawns = replay_->watching() ? ck::respawnsAt(replay_->timeline(), 0x7fffffff, &respawnTimes) : -1;
        *out = replayRunAt(replayCps_, replay_->timeMs(), respawnTimes, respawns);
        return true;
    }

    int replayTotal() const override {
        return replayCps_.size() > 1 && replayCps_.back() != 0x7fffffff ? static_cast<int>(replayCps_.size()) - 1 : -1;
    }
    void replayGone() override {}
    const HorizonHostApi* host() override { return host_; }
    const char* splitSource() const override {
        return forever_ ? (reader_ && reader_->run().cpsFromList ? "CP list" : "CP counter") : "Host events";
    }

private:
    // The engine's id table (map UIDs; in replays the input action names), searched in the exe once.
    void ensureIds() {
        if (idsTried_) return;
        idsTried_ = true;
        const HorizonGameInfo* gi = host_->game_info();
        const size_t size = gi ? ck::imageSize(mem_, gi->exe_base) : 0;
        if (size && ck::findIdTable(mem_, gi->exe_base, size, &ids_))
            host_->log(host_->plugin, HORIZON_LOG_INFO, "map UIDs: id table found (stride %d)", ids_.stride);
        else
            host_->log(host_->plugin, HORIZON_LOG_INFO, "map UIDs: id table not found; maps are kept by name");
        if (forever_) uidOffset_ = 0xdc;
    }

    const HorizonHostApi* host_;
    bool forever_ = false;
    ck::LiveMem mem_;
    std::unique_ptr<ck::Reader> reader_;
    std::unique_ptr<ck::ReplayWatcher> replay_;
    ck::IdTable ids_;
    bool idsTried_ = false;
    int uidOffset_ = -1;
    uintptr_t replayGhost_ = 0;  // the ghost whose checkpoint list is in replayCps_
    std::vector<int> replayCps_; // its checkpoint times, the finish last (unfinished: INT_MAX last)
};

} // namespace

std::unique_ptr<Game> makeGame(const HorizonHostApi* host) { return std::unique_ptr<Game>(new HorizonGame(host)); }

} // namespace wrh

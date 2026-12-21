// What WR Hunter reads from the game, behind one small interface (wr_hunter.cpp keeps the splits, the stats and the UI).
//   game_horizon.cpp  the Horizon client: TMNF/TMUF memory read only (client-common/gameread, replays through
//                     client-common/replayinput), map UIDs from the engine's id table, TMX through TM Horizon's bridge.
//   game_opentmf.cpp  OpenTMF: its plugin ABI (get_car_state, get_checkpoint_times, get_ghost, current_map) and TMX
//                     straight from the exchanges with http_request (tmx_direct.cpp answers the bridge's paths).
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "horizon_plugin.h"

#include "gameread.h"
#include "splits.h"

namespace wrh {

class Game {
public:
    virtual ~Game() {}
    // Splits read once a frame (TMNF/TMUF, OpenTMF); false: the host's CHECKPOINT events (ESWC, Sunrise, Original).
    virtual bool polled() const = 0;
    // The map's UID ("" unknown: the stats are kept by name).
    virtual std::string mapUid(const HorizonEvent* e) = 0;
    // The local player's run, read once a frame (polled() only). nullptr: no race.
    virtual const ck::Run* pollRun() = 0;
    // The fastest ghost of the race and all the race's ghosts (times only).
    virtual bool bestGhost(ck::GhostTimes* out) = 0;
    virtual bool raceGhosts(std::vector<ck::GhostTimes>* out) = 0;
    // Replays: true when the run widgets can follow a watched replay at all.
    virtual bool followsReplays() const = 0;
    // In a replay: the watched run at the replay's time. False: none found (yet); the run widgets stay hidden.
    virtual bool replayRun(ReplayRun* out) = 0;
    // The watched run's checkpoints without the finish (-1 unknown: the PB's or the target's count is shown).
    virtual int replayTotal() const = 0;
    // A replay ended or another one starts: forget the ghost found last.
    virtual void replayGone() = 0;
    // The host table WR Hunter uses: Horizon's own; on OpenTMF a copy whose bridge_request asks TMX directly.
    virtual const HorizonHostApi* host() = 0;
    // The plugin was switched off (HorizonPlugin_SetEnabled(0)): ends the open TMX requests where the host does not.
    // Returns how many there were (they are asked again when it is on).
    virtual int pause() { return 0; }
    // A second folder with replays of the player (with its trailing separator), "" none.
    virtual std::wstring ownReplays() const { return std::wstring(); }
    // "CP list" / "CP counter" / "Host events" (the menu's "This map" row).
    virtual const char* splitSource() const = 0;
};

std::unique_ptr<Game> makeGame(const HorizonHostApi* host);

} // namespace wrh

// WR Hunter: the split logic without game, ImGui or files. A run is a list of split times (the race time
// at each checkpoint, the finish last). Per map: personal best (its splits), gold sectors (the best time of
// each sector over all finished runs), the sum of best, attempts, resets and the last finished runs.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace wrh {

constexpr int kNoDelta = -2147483647 - 1;
constexpr size_t kMaxRuns = 100;

struct RunRecord {
    long long at = 0;          // unix seconds
    int time = -1;             // final time (ms)
    std::vector<int> splits;   // the finish last
    int respawns = -1;
    int lost = -1;             // ms lost to respawns (lostToRespawns), -1 unknown (older runs)
};

struct MapStats {
    std::string key, uid, name;
    int attempts = 0, resets = 0, finishes = 0;
    std::vector<int> pb;       // splits of the personal best (empty: none)
    std::vector<int> golds;    // best sector times, as many as pb has splits
    std::vector<RunRecord> runs; // finished runs, newest last
    int pbTime() const { return pb.empty() ? -1 : pb.back(); }
};

// Sector times of a split list (split i minus split i-1).
std::vector<int> sectors(const std::vector<int>& splits);
// Sum of the gold sectors, -1 while one is missing.
int sumOfBest(const MapStats& s);

struct FinishResult {
    bool pb = false;
    bool firstRun = false;
    std::vector<bool> gold;    // per sector: a new gold
};
// A finished run: history, PB, golds. A run with another split count than the PB (another route,
// laps) goes into the history only. now: unix seconds.
FinishResult applyFinish(MapStats& s, const std::vector<int>& splits, int respawns, long long now);

// What to compare with.
struct Comparison {
    std::string name;          // "Personal best", "TMX record (Player)", ...
    int time = -1;
    std::vector<int> splits;   // empty: nothing to compare with
};

struct Row {
    int index = 0;             // 0-based split index
    bool finish = false;
    int time = -1;             // this run's split time, -1 not reached
    int pbSplit = -1, targetSplit = -1;
    int dPb = kNoDelta, dTarget = kNoDelta;
    int prevDPb = kNoDelta, prevDTarget = kNoDelta; // the delta at the split before (colour: gaining/losing)
    int sector = -1;           // this run's sector time
    int gold = -1;             // the gold of this sector (before this run)
    bool isGold = false;       // this run beat the gold here
};

// The table for the live run (splits so far) against the PB and the target. count: number of splits of the
// map (PB, target or the live run, whichever knows). finished: the live run's last split is the finish.
// The last row is marked finish only when finished or when the PB/target gives the count.
std::vector<Row> buildRows(const std::vector<int>& live, const MapStats& s, const Comparison& target, bool finished = false);
int splitCount(const std::vector<int>& live, const MapStats& s, const Comparison& target);

// Live delta while driving between splits: once the race time passes the comparison's next split, the
// player is behind by at least (now - that split). kNoDelta while still in time.
int runningDelta(const std::vector<int>& live, int nowMs, const std::vector<int>& cmp);

// A usable split list: 1..kMaxSplits times, each > 0, strictly increasing (the finish last).
constexpr size_t kMaxSplits = 256;
bool saneSplits(const std::vector<int>& splits);
// Drops what an unusable split list left in the stats (0.3.0-rc on Original stored ~280 splits of -1 as the PB):
// a PB that is not sane goes with its golds, a run keeps only its final time.
void sanitize(MapStats& s);

// The host's CHECKPOINT events (ESWC, Sunrise, Original) -> real checkpoints. On Original the OnCheckpoint hook fires
// about 50 times within 0.1 s at every checkpoint (one event per call, each with the next index), with times that are
// -1 or stale. Events less than kSameCpMs after the previous one are the same checkpoint, unless their time is good
// and later than the last split (two checkpoints in one poll on ESWC). A time that is unknown, repeated or ahead of
// the run's own clock (ms since RACE_START) is replaced by that clock.
constexpr int kSameCpMs = 300;
class CpEvents {
public:
    void start(uint64_t nowMs);   // RACE_START
    void clear();                 // no run (map load, menu)
    // A CHECKPOINT event with the host's time at wall clock nowMs. True: a new checkpoint, *split its race time
    // (-1 unknown). lastSplit: the run's last split so far (0 none).
    bool add(int hostTime, uint64_t nowMs, int lastSplit, int* split);
    // True when the last checkpoint came less than kSameCpMs before nowMs (the finish line's own events).
    bool justTaken(uint64_t nowMs) const;

private:
    bool started_ = false, any_ = false;
    uint64_t start_ = 0, last_ = 0;
    int lastHost_ = -2;
};

// JSON (UTF-8) of the stats, and back. False on bad JSON.
std::string toJson(const MapStats& s);
bool fromJson(const std::string& text, MapStats* s);

// A file name for a map key (UID, or a local key): [A-Za-z0-9_-], at most 64 chars.
std::string fileKey(const std::string& key);
// File name of a copied record replay: "<map> - <driver>.Replay.Gbx", both parts reduced to [A-Za-z0-9 _.-] (anything
// else becomes '_'), trimmed, at most 40 chars each, never empty ("TMX record" / "record").
std::string replayFileName(const std::string& map, const std::string& driver);
// Local key for a map without UID: "local-" + FNV-1a of name and author time.
std::string localKey(const std::string& name, int authorTime);

// ---------------------------------------------------------------- TMX top list
// The answer of the launcher's GET /v1/tmx/records: the fastest replays of a map, one per driver, fastest first.
struct TopEntry {
    int rank = 0;              // 1-based
    int time = -1;             // ms
    std::string player;        // with colour codes, as TMX has it
    long long replayId = 0;
};
struct TopList {
    bool found = false;        // the map is on TMX and has replays
    bool more = false;         // TMX has more replays than listed
    std::string site;
    std::vector<TopEntry> entries;
};
// False on bad JSON or a missing "records" array. Entries without a replay id or a time are dropped.
bool parseTopList(const std::string& json, TopList* out);
// The exchange to try after `tried` when a map's UID was not found there ("" none left). United Forever looks on
// TMUF-X first, then TMNF-X (separate sites: TMUF-X does not list TMNF-X maps).
std::string nextSite(const std::vector<std::string>& sites, const std::string& tried);
// The `site` code for a replay request: the exchange the list really came from (TopList.site, "tmnf.exchange" or
// "tmuf.exchange"), else the code the list was asked for.
std::string replaySiteCode(const std::string& listSite, const std::string& asked);
// The launcher request for a record replay (older launchers ignore `site`).
std::string replayPath(const std::string& game, const std::string& listSite, long long replayId);
// Short text for a failed replay download (status: launcher HTTP status, or a negative bridge error).
const char* replayFailText(int status, bool bridgeRateLimit, bool notConnected);

// Time lost to respawns in a run (the "without respawns" time is the race time minus it). cps: race time at each
// checkpoint passed (in order, laps included); respawns: race time of each respawn press, in order. A respawn puts
// the car back on the last checkpoint, so it loses the time since that checkpoint, or since the previous respawn
// when that came later (several respawns at one checkpoint). Before the first checkpoint: since the start (0).
int lostToRespawns(const std::vector<int>& cps, const std::vector<int>& respawns);
// "-2.31 s from 3 respawns" ("" without respawns)
std::string lostText(int lostMs, int respawns);
// The run a replay shows (TMNF/TMUF), at the replay's time: its checkpoint times up to then (the ghost's list, the finish
// last), finished once the finish time is reached; respawns: the race times of the replay's respawn presses up to then,
// respawnCount -1 when the replay does not say (no "Respawn" action in its inputs). What the run widgets show in a replay.
struct ReplayRun {
    std::vector<int> live;      // checkpoints passed (the finish last once finished)
    int state = 0;              // 0 before the start, 1 running, 2 finished (as the player's own run)
    int nowMs = -1;             // the replay's race time
    std::vector<int> respawnAt; // race time of each respawn so far
    int respawns = -1;          // so far, -1 unknown
};
ReplayRun replayRunAt(const std::vector<int>& cps, int timeMs, const std::vector<int>& respawnTimes, int respawnCount);
// Where a time would land among the listed times (a listed time equal to it stays ahead). rank 0: no time.
// atLeast: the time is slower than every listed time and TMX has more, so only "this rank or worse" is known.
struct TopRank {
    int rank = 0;
    bool atLeast = false;
};
TopRank rankAmong(const TopList& list, int time);
// "#3", "#6+", "-" (no time).
std::string rankText(const TopRank& r);

// The race button of the TMX top list / "Race the record" (TMNF/TMUF: ghost into the running solo race when the host
// has ABI 1.6, else only from the main menu through the game's "Play against"). What it does now, and why not.
enum class RaceAction { Blocked, HandToMenu, AddGhost, LeaveRace };
struct RaceButton {
    RaceAction action = RaceAction::Blocked;
    const char* why = ""; // tooltip / status when blocked
};
// gameState: HorizonGameState. canAddGhost: Forever host with ABI >= 6.
RaceButton raceButton(bool online, bool compPatch, int gameState, bool forever, bool canAddGhost, bool leaving);

// The ghost I added to the solo race (TMX top row or Race the record), so the panels can name it: the game's own
// opponent list on the left does not show it. Pending: added after the finish, drives from the next restart.
enum class GhostState { None, Pending, Racing };
struct RaceGhost {
    GhostState state = GhostState::None;
    std::string name;          // "#2 Driver"
    int time = -1;             // its race time, ms
    std::vector<int> splits;   // the finish last (to find it in the race's ghost list)
    long long replayId = 0;    // its TMX top row (0: the TMX record, found by time)
};
// After play_map_file answered: live = HORIZON_OK (drives now), else HORIZON_OK_GHOST_AT_RESTART.
void ghostAdded(RaceGhost* g, const std::string& name, int time, const std::vector<int>& splits, long long replayId, bool live);
// A run (re)started: a pending ghost drives now.
void ghostRunStarted(RaceGhost* g);
// The race's ghost list was read (listRead false: no race or unreadable, nothing changes). The game rebuilds the list
// when the race ends or the opponents are picked again; once mine is no longer in it, it is not raced any more.
// raceTimes/cps: the list's ghosts. True when the state changed.
bool ghostListSeen(RaceGhost* g, bool listRead, const std::vector<int>& raceTimes, const std::vector<std::vector<int>>& cps);
// The TMX top row of the raced ghost: by replay id, else (the record) the first row with its time. -1: none.
int ghostTopRow(const RaceGhost& g, const TopList& list);
// "#2 Driver" for a TMX top row, "#1 Driver" for the record; "TMX ghost" without a driver.
std::string ghostLabel(int rank, const std::string& driver);

} // namespace wrh
